#include "es/srv/app/admin.hpp"

#include <utility>

namespace es::srv::app {

namespace {

using api::ErrorCode;

constexpr std::size_t kPage = api::kMaxAdminPage;

std::unexpected<ErrorCode> err(ErrorCode code) {
    return std::unexpected(code);
}

ErrorCode db_error(const infra::DbError& e) {
    return e.code == infra::DbErrc::constraint ? ErrorCode::conflict : ErrorCode::internal;
}

api::AdminUser to_dto(const infra::AdminUserRow& r) {
    api::AdminUser u;
    u.id = r.user.id;
    u.login = r.user.login;
    u.role = r.user.role;
    u.steam_id64 = r.steam_id64;
    u.created_at = r.user.created_at.value_or(0);
    u.disabled_at = r.user.disabled_at;
    u.devices = r.devices;
    return u;
}

}  // namespace

bool AdminService::audit(std::string_view actor, std::string_view action, std::optional<Id> user_id,
                         std::optional<Id> device_id, std::string_view detail) {
    // Zmiana już się wykonała; błąd zapisu dziennika wraca jako `internal`, żeby nie przeszedł po cichu.
    return audit_.record(infra::AuditEntry{now_(), actor, action, user_id, device_id, detail}).has_value();
}

AdminResult<api::AdminUser> AdminService::user_dto(Id user_id) {
    const auto row = accounts_->admin_user(user_id);
    if (!row) {
        return err(ErrorCode::internal);
    }
    if (!*row) {
        return err(ErrorCode::not_found);
    }
    return to_dto(**row);
}

AdminResult<bool> AdminService::is_last_admin(Id user_id) {
    const auto user = accounts_->find_user(user_id);
    const auto admins = accounts_->count_active_admins();
    if (!user || !admins) {
        return err(ErrorCode::internal);
    }
    if (!*user) {
        return err(ErrorCode::not_found);
    }
    return (*user)->is_admin() && *admins <= 1;
}

AdminResult<api::AdminUserPage> AdminService::users() {
    const auto rows = accounts_->admin_users(kPage);
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::AdminUserPage page;
    for (const infra::AdminUserRow& r : *rows) {
        page.items.push_back(to_dto(r));
    }
    return page;
}

AdminResult<api::AdminUser> AdminService::create_user(const api::AdminUserCreate& req,
                                                      std::string_view actor) {
    const auto id = auth_->create_user(req.login, req.password, req.role);
    if (!id) {
        return err(id.error());
    }
    if (req.steam_id64) {
        if (auto set = accounts_->set_steam_id(*id, req.steam_id64); !set) {
            // Konto bez żądanego `steam_id64` nie zostaje.
            if (auto undo = accounts_->delete_user(*id); !undo) {
                return err(ErrorCode::internal);
            }
            return err(db_error(set.error()));
        }
    }
    if (!audit(actor, "user.create", *id, std::nullopt, api::to_string(req.role))) {
        return err(ErrorCode::internal);
    }
    return user_dto(*id);
}

AdminResult<api::AdminUser> AdminService::patch_user(Id user_id, const api::AdminUserPatch& req,
                                                     std::string_view actor) {
    const bool loses_admin = (req.role && *req.role != api::UserRole::admin) || req.disabled.value_or(false);
    const auto last = is_last_admin(user_id);
    if (!last) {
        return err(last.error());
    }
    if (loses_admin && *last) {
        return err(ErrorCode::conflict);
    }
    if (req.password) {
        if (auto r = auth_->set_password(user_id, *req.password); !r) {
            return err(r.error());
        }
        if (!audit(actor, "user.password", user_id)) {
            return err(ErrorCode::internal);
        }
    }
    if (req.role) {
        if (auto r = accounts_->set_role(user_id, *req.role); !r) {
            return err(db_error(r.error()));
        }
        if (!audit(actor, "user.role", user_id, std::nullopt, api::to_string(*req.role))) {
            return err(ErrorCode::internal);
        }
    }
    if (req.steam_id64) {
        if (auto r = accounts_->set_steam_id(user_id, *req.steam_id64); !r) {
            return err(db_error(r.error()));
        }
        if (!audit(actor, "user.steam_id64", user_id)) {
            return err(ErrorCode::internal);
        }
    }
    if (req.disabled) {
        if (auto r = auth_->set_disabled(user_id, *req.disabled); !r) {
            return err(r.error());
        }
        if (!audit(actor, *req.disabled ? "user.disable" : "user.enable", user_id)) {
            return err(ErrorCode::internal);
        }
    }
    return user_dto(user_id);
}

AdminResult<void> AdminService::delete_user(Id user_id, std::string_view actor) {
    const auto last = is_last_admin(user_id);
    if (!last) {
        return err(last.error());
    }
    if (*last) {
        return err(ErrorCode::conflict);
    }
    const auto deleted = accounts_->delete_user(user_id);
    if (!deleted) {
        return err(db_error(deleted.error()));
    }
    if (!*deleted) {
        return err(ErrorCode::not_found);
    }
    if (!audit(actor, "user.delete", user_id)) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::EnrollCodeList> AdminService::enroll_codes() {
    const auto rows = accounts_->active_enroll_codes(now_());
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::EnrollCodeList list;
    for (const infra::EnrollCodeInfoRow& r : *rows) {
        list.items.push_back(api::EnrollCodeInfo{r.id, r.user_id, r.created_at, r.expires_at, r.used_at});
    }
    return list;
}

AdminResult<api::EnrollCodeCreated> AdminService::create_enroll_code(const api::EnrollCodeCreate& req,
                                                                     std::string_view actor) {
    const auto code = auth_->create_enroll_code(req.user_id, actor, UnixMs{req.ttl_s} * 1000);
    if (!code) {
        return err(code.error());
    }
    if (!audit(actor, "enroll_code.create", req.user_id)) {
        return err(ErrorCode::internal);
    }
    api::EnrollCodeCreated out;
    out.id = code->id;
    out.code = code->code;
    out.user_id = req.user_id;
    out.expires_at = code->expires_at;
    out.server_id = config_.server_id;
    out.cert_sha256 = config_.cert_sha256;
    out.enroll_uri = "esn-enroll:?host=" + config_.host + "&port=" + std::to_string(config_.port) +
                     "&code=" + code->code + "&fp=" + config_.cert_sha256;
    return out;
}

AdminResult<void> AdminService::revoke_enroll_code(Id code_id, std::string_view actor) {
    const auto revoked = accounts_->revoke_enroll_code(code_id);
    if (!revoked) {
        return err(ErrorCode::internal);
    }
    if (!*revoked) {
        return err(ErrorCode::not_found);
    }
    if (!audit(actor, "enroll_code.revoke", std::nullopt, std::nullopt, std::to_string(code_id))) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::EnrollRequestList> AdminService::enroll_requests() {
    auto items = auth_->list_pending();
    if (!items) {
        return err(items.error());
    }
    return api::EnrollRequestList{std::move(*items)};
}

AdminResult<void> AdminService::decide(Id request_id, bool allow, std::string_view actor) {
    if (auto r = auth_->decide(request_id, allow, actor); !r) {
        return err(r.error());
    }
    if (!audit(actor, allow ? "enroll_request.allow" : "enroll_request.deny", std::nullopt, std::nullopt,
               std::to_string(request_id))) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::AdminDevicePage> AdminService::devices(std::optional<Id> user_id,
                                                        std::optional<api::DeviceState> state) {
    const auto rows = accounts_->admin_devices(user_id, state, kPage);
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::AdminDevicePage page;
    for (const infra::AdminDeviceRow& r : *rows) {
        page.items.push_back(api::AdminDevice{r.device.id, r.device.user_id, r.login, r.device.name,
                                              r.device.state, r.device.created_at, r.device.last_seen,
                                              r.device.revoked_at});
    }
    return page;
}

AdminResult<void> AdminService::revoke_device(Id device_id, std::string_view actor) {
    if (auto r = auth_->revoke_device(device_id); !r) {
        return err(r.error());
    }
    if (!audit(actor, "device.revoke", std::nullopt, device_id)) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::SecretStatusList> AdminService::secrets() const {
    api::SecretStatusList list;
    for (std::size_t i = 0; i < api::enum_count<api::SecretName>; ++i) {
        const auto name = static_cast<api::SecretName>(i);
        // shortcut: sejf nie zapisuje czasu zmiany, więc `updated_at = null`; czas z `audit_log`, gdy panel
        // go pokaże.
        list.items.push_back(api::SecretStatus{name, secrets_->contains(api::to_string(name)), std::nullopt});
    }
    return list;
}

AdminResult<void> AdminService::put_secret(api::SecretName name, std::string value, std::string_view actor) {
    if (auto r = secrets_->set(api::to_string(name), infra::SecretValue(std::move(value))); !r) {
        return err(ErrorCode::internal);
    }
    if (!audit(actor, "secret.put", std::nullopt, std::nullopt, api::to_string(name))) {
        return err(ErrorCode::internal);
    }  // nazwa, nigdy wartość
    return {};
}

AdminResult<void> AdminService::delete_secret(api::SecretName name, std::string_view actor) {
    if (!secrets_->contains(api::to_string(name))) {
        return err(ErrorCode::not_found);
    }
    if (auto r = secrets_->erase(api::to_string(name)); !r) {
        return err(ErrorCode::internal);
    }
    if (!audit(actor, "secret.delete", std::nullopt, std::nullopt, api::to_string(name))) {
        return err(ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::app
