#pragma once

// Klient panelu lokalnego (docs/api/admin-local.yaml, ADR 0019) dla okna es-admin: typowane wywołania tras
// obsługiwanych przez serwer i kanał zdarzeń. Bez Qt; jedno połączenie pipe na obiekt, wywołania po kolei.

#include "es/api/dto.hpp"
#include "es/srv/admin_ipc/pipe.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::admin {

// Błąd dla operatora: co się stało (problem+json `detail` albo opis połączenia), bez danych żądania.
struct AdminError {
    int status = 0;  // 0 = brak odpowiedzi (pipe)
    std::string message;
};

template <class T>
using AdminResult = std::expected<T, AdminError>;

class AdminClient {
public:
    // `server_image` = oczekiwany obraz procesu serwera (kontrola tożsamości po stronie klienta, ADR 0019).
    [[nodiscard]] static AdminResult<AdminClient> connect(std::wstring_view pipe,
                                                          const std::filesystem::path& server_image);

    [[nodiscard]] AdminResult<std::vector<api::AdminUser>> users();
    [[nodiscard]] AdminResult<api::AdminUser> create_user(const api::AdminUserCreate& user);
    [[nodiscard]] AdminResult<void> set_disabled(std::int64_t user_id, bool disabled);

    [[nodiscard]] AdminResult<std::vector<api::EnrollCodeInfo>> enroll_codes();
    [[nodiscard]] AdminResult<api::EnrollCodeCreated> create_enroll_code(std::int64_t user_id);
    [[nodiscard]] AdminResult<void> revoke_enroll_code(std::int64_t code_id);

    // Strona serwera (6b-16).
    [[nodiscard]] AdminResult<api::WebAdminState> web_state();
    [[nodiscard]] AdminResult<api::WebInviteCreated> create_web_invite(const api::WebInviteCreate& invite);
    [[nodiscard]] AdminResult<void> delete_web_invite(std::int64_t invite_id);
    [[nodiscard]] AdminResult<void> unlink_google(std::int64_t user_id);

    [[nodiscard]] AdminResult<std::vector<api::EnrollRequestInfo>> enroll_requests();
    [[nodiscard]] AdminResult<void> decide(std::int64_t request_id, bool allow);

    [[nodiscard]] AdminResult<std::vector<api::AdminDevice>> devices();
    [[nodiscard]] AdminResult<void> revoke_device(std::int64_t device_id);

    [[nodiscard]] AdminResult<std::vector<api::Job>> jobs();
    [[nodiscard]] AdminResult<api::Job> start_job(api::ServerJobKind kind,
                                                  std::optional<std::string> target = {});
    [[nodiscard]] AdminResult<api::Job> job_action(std::int64_t job_id, api::ServerJobAction action);
    [[nodiscard]] AdminResult<void> purge_jobs(bool cancel_queued = false,
                                               std::optional<api::ServerJobKind> kind = std::nullopt);

    [[nodiscard]] AdminResult<api::SettingsView> settings();
    [[nodiscard]] AdminResult<api::SettingsView> set_setting(const std::string& key,
                                                             std::optional<int> value);
    // Sekrety serwera (DPAPI, `/admin/secrets`): lista zwraca tylko status `set`, bez wartości.
    [[nodiscard]] AdminResult<api::SecretStatusList> secrets();
    [[nodiscard]] AdminResult<void> set_secret(api::SecretName name, std::string value);
    // Plik klienta OAuth z Google Cloud: zapis obu wartości, potem zniszczenie pliku. Przy błędzie zapisu
    // plik zostaje. Komunikaty błędów bez treści pliku.
    [[nodiscard]] AdminResult<void> import_google_client(const std::filesystem::path& file);
    [[nodiscard]] AdminResult<void> delete_secret(api::SecretName name);

    // Konto GOG serwera (`/admin/gog/*`). Wklejony adres logowania nie trafia do komunikatów błędów.
    [[nodiscard]] AdminResult<api::GogStatus> gog_status();
    [[nodiscard]] AdminResult<api::GogLoginStart> gog_login_start();
    [[nodiscard]] AdminResult<api::GogStatus> gog_login_finish(const std::string& login_id,
                                                               const std::string& redirect_url);
    [[nodiscard]] AdminResult<api::JobsCreated> gog_sync(api::ServerJobKind job);
    // Akcja na grze GOG: `download`, `check`, `repair` (202) albo `delete` (204).
    [[nodiscard]] AdminResult<void> gog_game_action(const std::string& product_id, std::string_view action);
    [[nodiscard]] AdminResult<void> gog_disconnect();
    // Korzenie biblioteki (`/admin/library-roots`).
    [[nodiscard]] AdminResult<std::vector<api::LibraryRoot>> library_roots();
    [[nodiscard]] AdminResult<api::LibraryRoot> create_library_root(api::LibraryRootKind kind,
                                                                    std::string path);
    [[nodiscard]] AdminResult<void> scan_library_root(std::int64_t root_id);
    [[nodiscard]] AdminResult<void> forget_missing(std::int64_t root_id);
    [[nodiscard]] AdminResult<void> delete_library_root(std::int64_t root_id);
    [[nodiscard]] AdminResult<std::string> reload_server();
    [[nodiscard]] AdminResult<api::ServerListen> server_listen();
    [[nodiscard]] AdminResult<api::ServerListen> set_server_listen(const api::ServerListenChange& change);
    [[nodiscard]] AdminResult<void> restart_server();
    [[nodiscard]] AdminResult<api::ServerUpdate> server_update();
    // Serwer rozpakowuje czekającą wersję, zamyka się i uruchamia ją.
    [[nodiscard]] AdminResult<void> install_server_update();
    // Weryfikacja magazynu GOG w tle (5b-4a); 404 = brak magazynu GOG.
    [[nodiscard]] AdminResult<api::GogVerifyStatus> gog_verify_status();
    // Folder extras GOG na serwerze (5b-5); nullopt = nie wybrano.
    [[nodiscard]] AdminResult<api::GogExtrasFolder> gog_extras_folder();
    // Lista gier GOG (tytuł, id, build, rozmiar, stan).
    [[nodiscard]] AdminResult<api::GogGameList> gog_games();
    // Logo gry GOG (bajty obrazu); nullopt = gra jeszcze bez grafik na serwerze (404).
    [[nodiscard]] AdminResult<std::optional<std::string>> gog_logo(const std::string& product_id);
    [[nodiscard]] AdminResult<api::GogExtrasFolder> set_gog_extras_folder(std::optional<std::string> path);
    // Extras wszystkich gier (5c-12) i decyzja POBIERZ/POMIŃ dla pozycji.
    [[nodiscard]] AdminResult<api::GogExtraList> gog_extras();
    [[nodiscard]] AdminResult<void> set_gog_extra_decision(const std::string& product_id,
                                                           const std::string& extra_id, bool download);

    // Emulatory i rdzenie (6b-9a): lista, decyzja o wydaniu (`reject`, `revoke`), nowsza wersja rdzenia.
    [[nodiscard]] AdminResult<api::AdminEmulatorList> emulators();
    [[nodiscard]] AdminResult<void> approve_emulator(const std::string& id, std::int64_t release_id,
                                                     const std::string& sha256);
    [[nodiscard]] AdminResult<void> emulator_action(const std::string& id, std::int64_t release_id,
                                                    std::string_view action);
    [[nodiscard]] AdminResult<void> update_core(const std::string& core);
    // Platformy (8-31): domyślny emulator (nullopt = kolejność z katalogu) i skan samych jej folderów.
    [[nodiscard]] AdminResult<api::SystemEmulatorList> platforms();
    [[nodiscard]] AdminResult<void> set_platform_emulator(const std::string& system_id,
                                                          const std::optional<api::EmulatorChoice>& choice);
    [[nodiscard]] AdminResult<void> scan_platform(const std::string& system_id);

    // Kopie zapasowe bazy serwera (6b-17).
    // Nieużywane pliki (8-102): lista i zgoda na usuwanie (rusza zadanie `gc`).
    [[nodiscard]] AdminResult<api::AdminUnused> unused();
    [[nodiscard]] AdminResult<void> delete_unused();
    [[nodiscard]] AdminResult<api::AdminBackup> backup();
    [[nodiscard]] AdminResult<void> run_backup();
    [[nodiscard]] AdminResult<void> set_backup_folder(std::optional<std::string> path);

    // BIOS-y (6b-9b): folder na serwerze i stan potrzebnych plików.
    [[nodiscard]] AdminResult<api::AdminBios> bios();
    [[nodiscard]] AdminResult<void> set_bios_folder(std::optional<std::string> path);

    // Kanał zdarzeń w nowym połączeniu (to połączenie zostaje dla wywołań).
    [[nodiscard]] AdminResult<srv::admin_ipc::PipeClient::Events> open_events();

private:
    AdminClient(std::wstring pipe, std::filesystem::path image, srv::admin_ipc::PipeClient client);
    // `also` = drugi dopuszczalny status (0 = brak).
    [[nodiscard]] AdminResult<std::string> call(boost::beast::http::verb verb, const std::string& path,
                                                std::string body, unsigned expected, unsigned also = 0);

    std::wstring pipe_;
    std::filesystem::path image_;
    srv::admin_ipc::PipeClient client_;
};

}  // namespace es::admin
