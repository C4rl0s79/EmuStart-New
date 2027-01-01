#include "es/srv/app/admin.hpp"

#include "es/common/path.hpp"

#include <algorithm>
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

api::Job to_dto(const infra::JobRecord& r) {
    api::Job j;
    j.id = r.id;
    j.kind = r.kind;
    if (!r.target.empty()) {
        j.target = r.target;
    }
    j.state = r.state;
    j.priority = r.priority;
    j.attempts = r.attempts;
    j.next_run_at = r.next_run_at;
    j.progress_done = r.progress_done;
    j.progress_total = r.progress_total;
    if (!r.progress_phase.empty()) {
        j.progress_phase = r.progress_phase;
    }
    if (r.error) {
        j.error = api::JobError{ErrorCode::internal, r.error->substr(0, 512)};
    }
    j.created_at = r.created_at;
    j.updated_at = r.updated_at;
    return j;
}

// Rodzaje i cele z kontraktu `POST /admin/jobs` (admin-local.yaml).
bool target_allowed(api::ServerJobKind kind, const std::optional<std::string>& target) {
    using K = api::ServerJobKind;
    const bool digits = target && !target->empty() &&
                        std::ranges::all_of(*target, [](char c) { return c >= '0' && c <= '9'; });
    switch (kind) {
        case K::gc:
        case K::client_release_check:
        case K::launchbox_sync:
        case K::gog_verify:
        case K::emu_ingest:
            return !target;
        case K::rom_index:
            return !target || digits;
        case K::media_fetch:
            return digits;
        case K::description_resolve:
            return target == "igdb";
        case K::emu_check:
            return true;  // EmulatorId albo brak (wszystkie); wzorzec sprawdza parser
        default:
            return false;  // GOG, import i DAT tylko pośrednio
    }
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
    // Skrót hasła przed transakcją: zwalnia blokadę bazy, więc wszystkie warunki są sprawdzane dopiero po
    // nim.
    std::string pw_hash;
    if (req.password) {
        auto hashed = auth_->hash_password(*req.password);
        if (!hashed) {
            return err(hashed.error());
        }
        pw_hash = std::move(*hashed);
    }
    auto tx = accounts_->db().begin();
    if (!tx) {
        return err(ErrorCode::internal);
    }
    const auto last = is_last_admin(user_id);
    if (!last) {
        return err(last.error());
    }
    if (loses_admin && *last) {
        return err(ErrorCode::conflict);
    }
    if (req.password) {
        if (auto r = accounts_->set_password(user_id, pw_hash); !r) {
            return err(db_error(r.error()));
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
    if (!tx->commit()) {
        return err(ErrorCode::internal);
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

namespace {
AdminResult<api::EnrollCodeCreated> finish_enroll_code(
    AuthResult<EnrollCode> code, Id user_id, std::string_view actor, const AdminConfig& config,
    const std::function<bool(std::string_view, std::string_view, std::optional<Id>)>& audit_fn) {
    if (!code) {
        return std::unexpected(code.error());
    }
    if (!audit_fn(actor, "enroll_code.create", user_id)) {
        return std::unexpected(ErrorCode::internal);
    }
    api::EnrollCodeCreated out;
    out.id = code->id;
    out.code = code->code;
    out.user_id = user_id;
    out.expires_at = code->expires_at;
    out.server_id = config.server_id;
    out.cert_sha256 = config.cert_sha256;
    out.enroll_uri = config.enroll_uri(code->code);
    return out;
}
}  // namespace

AdminResult<api::EnrollCodeCreated> AdminService::create_enroll_code(const api::EnrollCodeCreate& req,
                                                                     std::string_view actor) {
    return finish_enroll_code(
        auth_->create_enroll_code(req.user_id, actor, UnixMs{req.ttl_s} * 1000), req.user_id, actor, config_,
        [this](std::string_view a, std::string_view op, std::optional<Id> id) { return audit(a, op, id); });
}

AdminResult<api::EnrollCodeCreated> AdminService::create_user_enroll_code(
    Id user_id, const api::UserEnrollCodeCreate& req) {
    const std::optional<std::string> transfer =
        req.vault_transfer ? std::optional(api::to_json(*req.vault_transfer)) : std::nullopt;
    return finish_enroll_code(
        auth_->create_enroll_code(user_id, "client", UnixMs{600} * 1000, transfer), user_id, "client",
        config_,
        [this](std::string_view a, std::string_view op, std::optional<Id> id) { return audit(a, op, id); });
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
    using N = api::SecretName;
    if ((name == N::igdb_client_id || name == N::igdb_client_secret) &&
        secrets_->contains(api::to_string(N::igdb_client_id)) &&
        secrets_->contains(api::to_string(N::igdb_client_secret))) {
        // Oba pola wpisane: zadanie od razu sprawdza klucz i rozpoznaje gry.
        const UnixMs now = now_();
        const auto id = jobs_->enqueue(api::ServerJobKind::description_resolve, "igdb", 0, now, now);
        if (!id || !jobs_->run_now(*id, now)) {
            return err(ErrorCode::internal);
        }
    }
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

AdminResult<api::JobPage> AdminService::jobs(std::optional<api::ServerJobState> state,
                                             std::optional<api::ServerJobKind> kind) {
    const auto rows = jobs_->list(state, kind, kPage);
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::JobPage page;
    for (const infra::JobRecord& r : *rows) {
        page.items.push_back(to_dto(r));
    }
    return page;
}

AdminResult<api::Job> AdminService::job(Id job_id) {
    const auto row = jobs_->find(job_id);
    if (!row) {
        return err(ErrorCode::internal);
    }
    if (!*row) {
        return err(ErrorCode::not_found);
    }
    return to_dto(**row);
}

AdminResult<JobStarted> AdminService::start_job(const api::JobCreate& req, std::string_view actor) {
    if (!target_allowed(req.kind, req.target) ||
        std::ranges::find(config_.runnable_jobs, req.kind) == config_.runnable_jobs.end()) {
        return err(ErrorCode::validation_failed);  // spoza kontraktu albo rodzaj jeszcze niedostępny
    }
    bool created = false;
    const UnixMs now = now_();
    const auto id = jobs_->enqueue(req.kind, req.target.value_or(""), 0, now, now, &created);
    if (!id) {
        return err(ErrorCode::internal);
    }
    if (created && !audit(actor, "job.start", std::nullopt, std::nullopt, api::to_string(req.kind))) {
        return err(ErrorCode::internal);
    }
    // Zadanie zaplanowane na później (np. dobowy przegląd) rusza od razu, a nie „kiedyś”.
    if (!created && !jobs_->start(*id, now)) {
        return err(ErrorCode::internal);
    }
    auto j = job(*id);
    if (!j) {
        return err(j.error());
    }
    return JobStarted{std::move(*j), created};
}

AdminResult<api::Job> AdminService::job_action(Id job_id, api::ServerJobAction action,
                                               std::string_view actor) {
    const auto current = jobs_->find(job_id);
    if (!current) {
        return err(ErrorCode::internal);
    }
    if (!*current) {
        return err(ErrorCode::not_found);
    }
    const UnixMs now = now_();
    infra::DbResult<bool> done = false;
    switch (action) {
        case api::ServerJobAction::pause: {
            // GC w trakcie usuwania nie czeka: wstrzymanie zostawiłoby zamrożoną listę bez końca przebiegu.
            const auto cp = jobs_->checkpoint(job_id, "gc");
            if (!cp) {
                return err(ErrorCode::internal);
            }
            if ((*current)->kind == api::ServerJobKind::gc && *cp) {
                return err(ErrorCode::conflict);
            }
            done = jobs_->pause(job_id, now);
            break;
        }
        case api::ServerJobAction::resume:
            done = jobs_->resume(job_id, now);
            break;
        case api::ServerJobAction::cancel:
            done = jobs_->cancel(job_id, now);
            break;
        case api::ServerJobAction::retry:
            done = jobs_->retry(job_id, now);
            break;
        case api::ServerJobAction::start:
            done = jobs_->start(job_id, now);
            break;
    }
    if (!done) {
        return err(ErrorCode::internal);
    }
    if (!*done) {
        return err(ErrorCode::conflict);
    }
    const std::string what = "job." + std::string(api::to_string(action));
    if (!audit(actor, what, std::nullopt, std::nullopt, std::to_string(job_id))) {
        return err(ErrorCode::internal);
    }
    return job(job_id);
}

AdminResult<void> AdminService::update_requested(std::string_view actor) {
    if (!audit(actor, "server.update")) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<void> AdminService::listen_changed(std::string_view actor) {
    if (!audit(actor, "server.listen")) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<void> AdminService::purge_jobs(bool cancel_queued, std::optional<api::ServerJobKind> kind,
                                           std::string_view actor) {
    if (jobs_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    const UnixMs now = now_();
    int cancelled = 0;
    if (cancel_queued) {
        const auto c = jobs_->cancel_queued(now, kind);
        if (!c) {
            return err(ErrorCode::internal);
        }
        cancelled = *c;
    }
    const auto removed = jobs_->purge_finished(kind);
    if (!removed) {
        return err(ErrorCode::internal);
    }
    std::string detail = "cancelled=" + std::to_string(cancelled) + " purged=" + std::to_string(*removed);
    if (kind) {
        detail += " kind=";
        detail += api::to_string(*kind);
    }
    if (!audit(actor, "jobs.purge", std::nullopt, std::nullopt, detail)) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::SettingsView> AdminService::settings() {
    const auto values = settings_.values();
    if (!values) {
        return err(ErrorCode::internal);
    }
    api::SettingsView view;
    view.values = *values;
    for (const api::SettingSpec& spec : api::kSettings) {
        view.defaults.emplace(std::string(spec.key), spec.def);
    }
    return view;
}

AdminResult<api::SettingsView> AdminService::patch_settings(const api::SettingsPatch& req,
                                                            std::string_view actor) {
    for (const auto& [key, value] : req.changes) {
        if (auto r = settings_.set(key, value); !r) {
            return err(r.error().code == infra::DbErrc::misuse ? ErrorCode::validation_failed
                                                               : ErrorCode::internal);
        }
        const std::string detail = key + "=" + (value ? std::to_string(*value) : std::string("default"));
        if (!audit(actor, "settings.set", std::nullopt, std::nullopt, detail)) {
            return err(ErrorCode::internal);
        }
    }
    return settings();
}

AdminResult<api::LibraryRootList> AdminService::library_roots() {
    auto items = roots_.list();
    if (!items) {
        return err(ErrorCode::internal);
    }
    return api::LibraryRootList{std::move(*items)};
}

AdminResult<api::LibraryRoot> AdminService::create_library_root(const api::LibraryRootCreate& req,
                                                                std::string_view actor) {
    const auto dir = infra::check_root_dir(common::path_of(req.path));
    if (!dir) {
        return err(ErrorCode::invalid_path);
    }
    // Ta sama postać co korzeń (krótkie nazwy 8.3, np. `RUNNER~1`, i wielkość liter z dysku).
    const std::filesystem::path data = infra::check_root_dir(config_.data_dir).value_or(config_.data_dir);
    if (!config_.data_dir.empty() && (infra::path_within(*dir, data) || infra::path_within(data, *dir))) {
        return err(ErrorCode::invalid_path);
    }
    auto existing = roots_.list();
    if (!existing) {
        return err(ErrorCode::internal);
    }
    for (const api::LibraryRoot& r : *existing) {
        const std::filesystem::path other = common::path_of(r.path);
        if ((r.kind == api::LibraryRootKind::gog && req.kind == api::LibraryRootKind::gog) ||
            infra::path_within(*dir, other) || infra::path_within(other, *dir)) {
            return err(ErrorCode::conflict);  // drugi `gog` albo korzenie zagnieżdżone
        }
    }
    const std::string path = common::utf8_of(*dir);
    const auto id = roots_.insert(req, path, now_());
    if (!id) {
        return err(db_error(id.error()));
    }
    if (!audit(actor, "library_root.create", std::nullopt, std::nullopt,
               std::string(api::to_string(req.kind)) + " " + std::to_string(*id))) {
        return err(ErrorCode::internal);
    }
    if (req.kind == api::LibraryRootKind::roms && jobs_ != nullptr) {
        const app::UnixMs now = now_();
        if (!jobs_->enqueue(api::ServerJobKind::rom_index, std::to_string(*id), 0, now, now)) {
            return err(ErrorCode::internal);
        }
    }
    auto all = roots_.list();
    if (!all) {
        return err(ErrorCode::internal);
    }
    const auto it = std::ranges::find(*all, *id, &api::LibraryRoot::id);
    return it == all->end() ? err(ErrorCode::internal) : AdminResult<api::LibraryRoot>(*it);
}

namespace {

// Najwyżej `max` znaków (punktów kodowych UTF-8), bez rozcinania znaku; znaki sterujące → spacja.
std::string display_text(std::string_view s, std::size_t max = 256) {
    std::string out;
    std::size_t points = 0;
    for (char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if ((u & 0xC0U) != 0x80U && ++points > max) {
            break;
        }
        out.push_back(u < 0x20 || u == 0x7F ? ' ' : c);
    }
    return out;
}

}  // namespace

AdminResult<api::GogGameList> AdminService::gog_games() {
    auto rows = gog_.games(api::kMaxGogGames);
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::GogGameList out;
    out.items.reserve(rows->size());
    for (infra::GogGameRow& r : *rows) {
        out.items.push_back(api::GogGame{
            std::move(r.product_id), display_text(r.title), std::move(r.build_id), r.size, r.download_bytes,
            r.reused_bytes, r.state, r.error ? std::optional(display_text(*r.error)) : std::nullopt});
    }
    return out;
}

AdminResult<api::GogExtraList> AdminService::gog_extras() {
    auto rows = gog_.all_extras(api::kMaxGogExtras);
    if (!rows) {
        return err(ErrorCode::internal);
    }
    api::GogExtraList out;
    out.items.reserve(rows->size());
    for (infra::GogExtraItemRow& r : *rows) {
        out.items.push_back(api::GogExtraItem{std::move(r.product_id), display_text(r.title),
                                              std::move(r.extra.extra_id), display_text(r.extra.name),
                                              static_cast<std::int64_t>(r.extra.size), r.extra.cls,
                                              r.extra.decision, r.extra.unavailable});
    }
    return out;
}

AdminResult<void> AdminService::set_gog_extra_decision(std::string_view product_id, std::string_view extra_id,
                                                       const api::GogExtraDecision& req,
                                                       std::string_view actor) {
    const auto set = gog_.set_extra_decision(
        product_id, extra_id,
        req.download ? api::ExtrasDecision::include_admin : api::ExtrasDecision::exclude_admin);
    if (!set) {
        return err(ErrorCode::internal);
    }
    if (!*set) {
        return err(ErrorCode::not_found);
    }
    const auto product = gog_.product(product_id);
    if (!product) {
        return err(ErrorCode::internal);
    }
    if (*product && (*product)->current_build_id) {  // niepobrana gra: decyzja czeka na pierwsze pobranie
        const UnixMs now = now_();
        const auto id = jobs_->enqueue(api::ServerJobKind::gog_ingest, std::string(product_id), 0, now, now);
        if (!id || !jobs_->run_now(*id, now)) {
            return err(ErrorCode::internal);
        }
    }
    if (!audit(
            actor, "gog.extra_decision", std::nullopt, std::nullopt,
            std::string(product_id) + "/" + std::string(extra_id) + (req.download ? " pobierz" : " pomiń"))) {
        return err(ErrorCode::internal);
    }
    return {};
}

AdminResult<api::AdminUnused> AdminService::unused() {
    if (content_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    auto out = content_->gc_preview(now_());
    if (!out) {
        return err(ErrorCode::internal);
    }
    for (api::AdminUnusedItem& x : out->items) {
        x.title = display_text(x.title);
        x.label = display_text(x.label);
    }
    return std::move(*out);
}

AdminResult<void> AdminService::delete_unused(std::string_view actor) {
    if (content_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    if (!content_->gc_allow() ||
        !audit(actor, "gc.allow", std::nullopt, std::nullopt, "zgoda na usuwanie nieużywanych plików")) {
        return err(ErrorCode::internal);
    }
    auto job = start_job({api::ServerJobKind::gc, std::nullopt}, actor);
    if (!job) {
        return err(job.error());
    }
    return {};
}

AdminResult<api::AdminBackup> AdminService::backup() {
    if (backup_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    auto folder = settings_.text(infra::kBackupFolderKey);
    if (!folder) {
        return err(ErrorCode::internal);
    }
    const infra::DbBackup::Status s = backup_->status();
    api::AdminBackup out{std::move(*folder), s.running, s.error, {}};
    for (const auto& c : s.copies) {
        out.copies.push_back({c.name, c.at, c.size, c.delivered});
    }
    return out;
}

AdminResult<void> AdminService::run_backup(std::string_view actor) {
    if (backup_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    if (!audit(actor, "backup.run")) {
        return err(ErrorCode::internal);
    }
    backup_->request();
    return {};
}

AdminResult<void> AdminService::set_backup_folder(const api::GogExtrasFolder& req, std::string_view actor) {
    if (backup_ == nullptr) {
        return err(ErrorCode::not_found);
    }
    std::optional<std::filesystem::path> dir;
    if (req.path) {
        auto checked = infra::check_root_dir(common::path_of(*req.path));
        if (!checked) {
            return err(ErrorCode::invalid_path);
        }
        dir = std::move(*checked);
    }
    if (!settings_.set_text(infra::kBackupFolderKey,
                            dir ? std::optional(common::utf8_of(*dir)) : std::nullopt) ||
        !audit(actor, "backup.folder", std::nullopt, std::nullopt, dir ? "set" : "cleared")) {
        return err(ErrorCode::internal);
    }
    backup_->set_folder(std::move(dir));
    return {};
}

AdminResult<api::GogExtrasFolder> AdminService::gog_extras_folder() {
    auto path = gog_.extras_folder();
    if (!path) {
        return err(ErrorCode::internal);
    }
    return api::GogExtrasFolder{std::move(*path)};
}

AdminResult<api::GogExtrasFolder> AdminService::set_gog_extras_folder(const api::GogExtrasFolder& req,
                                                                      std::string_view actor) {
    std::optional<std::string> path;
    if (req.path) {
        const auto dir = infra::check_root_dir(common::path_of(*req.path));
        if (!dir) {
            return err(ErrorCode::invalid_path);
        }
        const std::filesystem::path data = infra::check_root_dir(config_.data_dir).value_or(config_.data_dir);
        if (!config_.data_dir.empty() && (infra::path_within(*dir, data) || infra::path_within(data, *dir))) {
            return err(ErrorCode::invalid_path);
        }
        auto roots = roots_.list();
        if (!roots) {
            return err(ErrorCode::internal);
        }
        for (const api::LibraryRoot& r : *roots) {
            const std::filesystem::path other = common::path_of(r.path);
            if (infra::path_within(*dir, other) || infra::path_within(other, *dir)) {
                return err(ErrorCode::conflict);  // extras nie w korzeniu biblioteki ani archiwum GOG
            }
        }
        path = common::utf8_of(*dir);
    }
    if (!gog_.set_extras_folder(path, now_())) {
        return err(ErrorCode::internal);
    }
    if (!audit(actor, "gog.extras_folder", std::nullopt, std::nullopt, path ? "set" : "cleared")) {
        return err(ErrorCode::internal);
    }
    return api::GogExtrasFolder{std::move(path)};
}

AdminResult<api::JobsCreated> AdminService::scan_library_root(Id root_id, std::string_view actor,
                                                              bool forget_missing) {
    const auto all = roots_.list();
    if (!all) {
        return err(ErrorCode::internal);
    }
    const auto root = std::ranges::find(*all, root_id, &api::LibraryRoot::id);
    if (root == all->end()) {
        return err(ErrorCode::not_found);
    }
    if (root->kind != api::LibraryRootKind::roms) {
        return err(ErrorCode::validation_failed);
    }
    const UnixMs now = now_();
    const std::string target = (forget_missing ? "missing:" : "") + std::to_string(root_id);
    const auto id = jobs_->enqueue(api::ServerJobKind::rom_index, target, 0, now, now);
    if (!id || !jobs_->start(*id, now) ||
        !audit(actor, forget_missing ? "library_root.forget_missing" : "library_root.scan", std::nullopt,
               std::nullopt, std::to_string(root_id))) {
        return err(ErrorCode::internal);
    }
    return api::JobsCreated{{*id}};
}

AdminResult<void> AdminService::delete_library_root(Id root_id, std::string_view actor) {
    const auto r = roots_.remove(root_id);
    if (!r) {
        return err(ErrorCode::internal);
    }
    if (*r == infra::RootRemoval::not_found) {
        return err(ErrorCode::not_found);
    }
    if (*r == infra::RootRemoval::in_use) {
        return err(ErrorCode::conflict);
    }
    if (!audit(actor, "library_root.delete", std::nullopt, std::nullopt, std::to_string(root_id))) {
        return err(ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::app
