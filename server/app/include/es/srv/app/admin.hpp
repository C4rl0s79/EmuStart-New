#pragma once

// Panel lokalny (ADR 0019, admin-local.yaml): konta, kody rejestracji, zgłoszenia, urządzenia, sekrety.
// Wywołujący jest już sprawdzony przez pipe (SID konta serwera, sesja konsoli); `actor` = `local:<SID>`
// trafia do `audit_log` przy każdej zmianie stanu. Wartości sekretów i haseł nigdy nie wracają ani nie
// trafiają do dziennika.

#include "es/api/dto.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/infra/account_store.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/secret_store.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::app {

// Dane serwera do `enroll_uri` (kod QR): adres i port nasłuchu prywatnego, `server_id` i pin SPKI.
struct AdminConfig {
    std::string server_id;
    std::string cert_sha256;
    std::string host;
    std::uint16_t port = 0;
};

template <class T>
using AdminResult = std::expected<T, api::ErrorCode>;

class AdminService {
public:
    AdminService(infra::AccountStore& accounts, AuthService& auth, infra::SecretStore& secrets,
                 AdminConfig config, std::function<UnixMs()> now)
        : accounts_(&accounts),
          audit_(accounts.db()),
          auth_(&auth),
          secrets_(&secrets),
          config_(std::move(config)),
          now_(std::move(now)) {}

    [[nodiscard]] AdminResult<api::AdminUserPage> users();
    // Pierwsze konto administratora powstaje tutaj (T-08). Login zajęty albo `steam_id64` innego konta →
    // conflict.
    [[nodiscard]] AdminResult<api::AdminUser> create_user(const api::AdminUserCreate& req,
                                                          std::string_view actor);
    // Odebranie roli albo blokada ostatniego aktywnego administratora → conflict.
    [[nodiscard]] AdminResult<api::AdminUser> patch_user(Id user_id, const api::AdminUserPatch& req,
                                                         std::string_view actor);
    [[nodiscard]] AdminResult<void> delete_user(Id user_id, std::string_view actor);

    [[nodiscard]] AdminResult<api::EnrollCodeList> enroll_codes();
    [[nodiscard]] AdminResult<api::EnrollCodeCreated> create_enroll_code(const api::EnrollCodeCreate& req,
                                                                         std::string_view actor);
    [[nodiscard]] AdminResult<void> revoke_enroll_code(Id code_id, std::string_view actor);

    [[nodiscard]] AdminResult<api::EnrollRequestList> enroll_requests();
    [[nodiscard]] AdminResult<void> decide(Id request_id, bool allow, std::string_view actor);

    [[nodiscard]] AdminResult<api::AdminDevicePage> devices(std::optional<Id> user_id,
                                                            std::optional<api::DeviceState> state);
    [[nodiscard]] AdminResult<void> revoke_device(Id device_id, std::string_view actor);

    [[nodiscard]] AdminResult<api::SecretStatusList> secrets() const;
    [[nodiscard]] AdminResult<void> put_secret(api::SecretName name, std::string value,
                                               std::string_view actor);
    [[nodiscard]] AdminResult<void> delete_secret(api::SecretName name, std::string_view actor);

private:
    [[nodiscard]] AdminResult<api::AdminUser> user_dto(Id user_id);
    [[nodiscard]] AdminResult<bool> is_last_admin(Id user_id);
    [[nodiscard]] bool audit(std::string_view actor, std::string_view action,
                             std::optional<Id> user_id = std::nullopt,
                             std::optional<Id> device_id = std::nullopt, std::string_view detail = {});

    infra::AccountStore* accounts_;
    infra::AuditStore audit_;
    AuthService* auth_;
    infra::SecretStore* secrets_;
    AdminConfig config_;
    std::function<UnixMs()> now_;
};

}  // namespace es::srv::app
