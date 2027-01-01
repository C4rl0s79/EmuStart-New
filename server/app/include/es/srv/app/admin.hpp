#pragma once

// Panel lokalny (ADR 0019, admin-local.yaml): konta, kody rejestracji, zgłoszenia, urządzenia, sekrety.
// Wywołujący jest już sprawdzony przez pipe (SID konta serwera, sesja konsoli); `actor` = `local:<SID>`
// trafia do `audit_log` przy każdej zmianie stanu. Wartości sekretów i haseł nigdy nie wracają ani nie
// trafiają do dziennika.

#include "es/api/dto.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/infra/account_store.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_root_store.hpp"
#include "es/srv/infra/secret_store.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::app {

// Dane serwera do `enroll_uri` (kod QR): adres i port nasłuchu prywatnego, `server_id` i pin SPKI.
struct AdminConfig {
    std::string server_id;
    std::string cert_sha256;
    // Link `esn-enroll:` z jednorazowym kodem i wszystkimi adresami serwera.
    std::function<std::string(std::string_view code)> enroll_uri;
    // Rodzaje zadań z zarejestrowaną obsługą w `JobExecutor`: tylko je wolno uruchomić ręcznie.
    std::vector<api::ServerJobKind> runnable_jobs;
    // `<server_data>`: korzeń biblioteki nie może być w nim ani go zawierać (ADR 0016).
    std::filesystem::path data_dir;
};

// Wynik ręcznego uruchomienia: `created = false` → to samo zadanie było już w kolejce (200 zamiast 202).
struct JobStarted {
    api::Job job;
    bool created = false;
};

template <class T>
using AdminResult = std::expected<T, api::ErrorCode>;

class AdminService {
public:
    AdminService(infra::AccountStore& accounts, AuthService& auth, infra::SecretStore& secrets,
                 infra::JobStore& jobs, AdminConfig config, std::function<UnixMs()> now)
        : accounts_(&accounts),
          audit_(accounts.db()),
          settings_(accounts.db()),
          roots_(accounts.db()),
          gog_(accounts.db()),
          auth_(&auth),
          secrets_(&secrets),
          jobs_(&jobs),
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
    [[nodiscard]] AdminResult<api::EnrollCodeCreated> create_user_enroll_code(
        Id user_id, const api::UserEnrollCodeCreate& req);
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

    [[nodiscard]] AdminResult<api::JobPage> jobs(std::optional<api::ServerJobState> state,
                                                 std::optional<api::ServerJobKind> kind);
    [[nodiscard]] AdminResult<api::Job> job(Id job_id);
    [[nodiscard]] AdminResult<JobStarted> start_job(const api::JobCreate& req, std::string_view actor);
    // Niedozwolone przejście → conflict; wstrzymanie `gc` w trakcie usuwania → conflict.
    [[nodiscard]] AdminResult<api::Job> job_action(Id job_id, api::ServerJobAction action,
                                                   std::string_view actor);
    // Czyści zakończone/anulowane/błędne z kolejki; `cancel_queued` wcześniej anuluje oczekujące (bez
    // `running`).
    [[nodiscard]] AdminResult<void> purge_jobs(bool cancel_queued, std::optional<api::ServerJobKind> kind,
                                               std::string_view actor);

    [[nodiscard]] AdminResult<api::SettingsView> settings();
    [[nodiscard]] AdminResult<api::SettingsView> patch_settings(const api::SettingsPatch& req,
                                                                std::string_view actor);

    // Korzenie biblioteki (`/admin/library-roots`): lista, dodanie po walidacji ścieżki, usunięcie.
    [[nodiscard]] AdminResult<api::LibraryRootList> library_roots();
    [[nodiscard]] AdminResult<api::LibraryRoot> create_library_root(const api::LibraryRootCreate& req,
                                                                    std::string_view actor);
    // Skan całego folderu ROM-ów, także nowych folderów platform; trwający skan nie jest dublowany (8-49).
    // `forget_missing`: przy okazji usuwa z listy gry, których plików nie ma na dysku (8-98).
    [[nodiscard]] AdminResult<api::JobsCreated> scan_library_root(Id root_id, std::string_view actor,
                                                                  bool forget_missing = false);
    [[nodiscard]] AdminResult<void> delete_library_root(Id root_id, std::string_view actor);

    // Wpis `server.listen` po zmianie adresu serwera w panelu (sam nasłuch przełącza `Server`).
    [[nodiscard]] AdminResult<void> listen_changed(std::string_view actor);
    [[nodiscard]] AdminResult<void> update_requested(std::string_view actor);

    // Folder extras GOG (5b-5): ta sama kontrola co korzeń biblioteki; nie w katalogu danych serwera ani w
    // korzeniu biblioteki (i odwrotnie). `path` = null → extras nie są pobierane.
    [[nodiscard]] AdminResult<api::GogExtrasFolder> gog_extras_folder();
    // Kopie zapasowe (6b-17). Bez `set_backup`: `not_found`.
    void set_backup(infra::DbBackup* backup) noexcept { backup_ = backup; }
    [[nodiscard]] AdminResult<api::AdminBackup> backup();
    [[nodiscard]] AdminResult<void> run_backup(std::string_view actor);
    [[nodiscard]] AdminResult<void> set_backup_folder(const api::GogExtrasFolder& req,
                                                      std::string_view actor);
    // Nieużywane pliki (8-102): co usunie `gc` i zgoda na usuwanie. Bez `set_content`: `not_found`.
    void set_content(infra::ContentStore* content) noexcept { content_ = content; }
    [[nodiscard]] AdminResult<api::AdminUnused> unused();
    [[nodiscard]] AdminResult<void> delete_unused(std::string_view actor);
    // Lista gier GOG w panelu; tytuł i błąd skrócone do 256 znaków.
    [[nodiscard]] AdminResult<api::GogGameList> gog_games();
    // Extras wszystkich gier (5c-12): najpierw czekające na decyzję; nazwy skrócone do 256 znaków.
    [[nodiscard]] AdminResult<api::GogExtraList> gog_extras();
    // POBIERZ / POMIŃ pozycji extras na stałe; pobrana gra dostaje `gog_ingest` (pobranie albo nowe `gogx`).
    [[nodiscard]] AdminResult<void> set_gog_extra_decision(std::string_view product_id,
                                                           std::string_view extra_id,
                                                           const api::GogExtraDecision& req,
                                                           std::string_view actor);
    [[nodiscard]] AdminResult<api::GogExtrasFolder> set_gog_extras_folder(const api::GogExtrasFolder& req,
                                                                          std::string_view actor);

private:
    [[nodiscard]] AdminResult<api::AdminUser> user_dto(Id user_id);
    [[nodiscard]] AdminResult<bool> is_last_admin(Id user_id);
    [[nodiscard]] bool audit(std::string_view actor, std::string_view action,
                             std::optional<Id> user_id = std::nullopt,
                             std::optional<Id> device_id = std::nullopt, std::string_view detail = {});

    infra::AccountStore* accounts_;
    infra::AuditStore audit_;
    infra::DbBackup* backup_ = nullptr;
    infra::ContentStore* content_ = nullptr;
    infra::SettingsStore settings_;
    infra::LibraryRootStore roots_;
    infra::GogStore gog_;
    AuthService* auth_;
    infra::SecretStore* secrets_;
    infra::JobStore* jobs_;
    AdminConfig config_;
    std::function<UnixMs()> now_;
};

}  // namespace es::srv::app
