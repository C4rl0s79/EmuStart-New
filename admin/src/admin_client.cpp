#include "es/admin/admin_client.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>

#include <chrono>
#include <fstream>
#include <system_error>
#include <utility>

namespace es::admin {

namespace {

namespace bhttp = boost::beast::http;
namespace ipc = srv::admin_ipc;

constexpr auto kConnectTimeout = std::chrono::seconds(5);

std::unexpected<AdminError> fail(int status, std::string message) {
    return std::unexpected(AdminError{status, std::move(message)});
}

template <class T>
AdminResult<T> parsed(const api::ParseResult<T>& r, std::string_view what) {
    if (!r) {
        std::string msg = "odpowiedź serwera spoza kontraktu: " + std::string(what);
        if (!r.error().pointer.empty() || !r.error().reason.empty()) {
            msg += " (";
            if (!r.error().pointer.empty()) {
                msg += r.error().pointer + ": ";
            }
            msg += r.error().reason + ")";
        }
        return fail(502, std::move(msg));
    }
    return *r;
}

}  // namespace

AdminClient::AdminClient(std::wstring pipe, std::filesystem::path image, ipc::PipeClient client)
    : pipe_(std::move(pipe)), image_(std::move(image)), client_(std::move(client)) {}

AdminResult<AdminClient> AdminClient::connect(std::wstring_view pipe,
                                              const std::filesystem::path& server_image) {
    auto c = ipc::PipeClient::connect(pipe, server_image, kConnectTimeout);
    if (!c) {
        return fail(0, c.error().message);
    }
    return AdminClient(std::wstring(pipe), server_image, std::move(*c));
}

AdminResult<std::string> AdminClient::call(bhttp::verb verb, const std::string& path, std::string body,
                                           unsigned expected, unsigned also) {
    ipc::Request req{verb, "/api/v1/admin/" + path, 11};
    req.keep_alive(true);
    if (!body.empty()) {
        req.set(bhttp::field::content_type, "application/json");
        req.body() = std::move(body);
    }
    auto res = client_.send(std::move(req));
    if (!res) {
        return fail(0, res.error().message);
    }
    if (res->result_int() != expected && (also == 0 || res->result_int() != also)) {
        // Szczegół z problem+json, gdy jest; bez treści żądania (hasła).
        const auto problem = api::parse_problem(res->body());
        return fail(static_cast<int>(res->result_int()),
                    problem && problem->detail ? *problem->detail
                                               : "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return std::move(res->body());
}

AdminResult<std::vector<api::AdminUser>> AdminClient::users() {
    auto body = call(bhttp::verb::get, "users", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto page = parsed(api::parse_admin_user_page(*body), "konta");
    if (!page) {
        return std::unexpected(std::move(page.error()));
    }
    return std::move(page->items);
}

AdminResult<api::AdminUser> AdminClient::create_user(const api::AdminUserCreate& user) {
    auto body = call(bhttp::verb::post, "users", api::to_json(user), 201);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_admin_user(*body), "konto");
}

AdminResult<void> AdminClient::set_disabled(std::int64_t user_id, bool disabled) {
    api::AdminUserPatch patch;
    patch.disabled = disabled;
    auto body = call(bhttp::verb::patch, "users/" + std::to_string(user_id), api::to_json(patch), 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::vector<api::EnrollCodeInfo>> AdminClient::enroll_codes() {
    auto body = call(bhttp::verb::get, "enroll-codes", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto list = parsed(api::parse_enroll_code_list(*body), "kody");
    if (!list) {
        return std::unexpected(std::move(list.error()));
    }
    return std::move(list->items);
}

AdminResult<api::EnrollCodeCreated> AdminClient::create_enroll_code(std::int64_t user_id) {
    auto body =
        call(bhttp::verb::post, "enroll-codes", api::to_json(api::EnrollCodeCreate{user_id, 600}), 201);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_enroll_code_created(*body), "kod");
}

AdminResult<void> AdminClient::revoke_enroll_code(std::int64_t code_id) {
    auto body = call(bhttp::verb::delete_, "enroll-codes/" + std::to_string(code_id), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::WebAdminState> AdminClient::web_state() {
    auto body = call(bhttp::verb::get, "web", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_web_admin_state(*body), "strona");
}

AdminResult<api::WebInviteCreated> AdminClient::create_web_invite(const api::WebInviteCreate& invite) {
    auto body = call(bhttp::verb::post, "web/invites", api::to_json(invite), 201);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_web_invite_created(*body), "zaproszenie");
}

AdminResult<void> AdminClient::delete_web_invite(std::int64_t invite_id) {
    auto body = call(bhttp::verb::delete_, "web/invites/" + std::to_string(invite_id), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::unlink_google(std::int64_t user_id) {
    auto body = call(bhttp::verb::delete_, "web/links/" + std::to_string(user_id), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::vector<api::EnrollRequestInfo>> AdminClient::enroll_requests() {
    auto body = call(bhttp::verb::get, "enroll-requests", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto list = parsed(api::parse_enroll_request_list(*body), "zgłoszenia");
    if (!list) {
        return std::unexpected(std::move(list.error()));
    }
    return std::move(list->items);
}

AdminResult<void> AdminClient::decide(std::int64_t request_id, bool allow) {
    auto body = call(bhttp::verb::post, "enroll-requests/" + std::to_string(request_id) + "/decision",
                     api::to_json(api::EnrollDecision{allow}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::vector<api::AdminDevice>> AdminClient::devices() {
    auto body = call(bhttp::verb::get, "devices", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto page = parsed(api::parse_admin_device_page(*body), "urządzenia");
    if (!page) {
        return std::unexpected(std::move(page.error()));
    }
    return std::move(page->items);
}

AdminResult<void> AdminClient::revoke_device(std::int64_t device_id) {
    auto body = call(bhttp::verb::delete_, "devices/" + std::to_string(device_id), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::vector<api::Job>> AdminClient::jobs() {
    auto body = call(bhttp::verb::get, "jobs", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto page = parsed(api::parse_job_page(*body), "zadania");
    if (!page) {
        return std::unexpected(std::move(page.error()));
    }
    return std::move(page->items);
}

AdminResult<api::Job> AdminClient::start_job(api::ServerJobKind kind, std::optional<std::string> target) {
    // 202 = zakolejkowane nowe zadanie, 200 = to samo już czeka (admin-local.yaml); w obu razach odpowiedź to
    // zadanie.
    auto body =
        call(bhttp::verb::post, "jobs", api::to_json(api::JobCreate{kind, std::move(target)}), 202, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_job(*body), "zadanie");
}

AdminResult<api::Job> AdminClient::job_action(std::int64_t job_id, api::ServerJobAction action) {
    auto body = call(bhttp::verb::post,
                     "jobs/" + std::to_string(job_id) + "/" + std::string(api::to_string(action)), {}, 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_job(*body), "zadanie");
}

AdminResult<void> AdminClient::purge_jobs(bool cancel_queued, std::optional<api::ServerJobKind> kind) {
    std::string path = "jobs";
    std::string sep = "?";
    if (cancel_queued) {
        path += sep + "cancel_queued=1";
        sep = "&";
    }
    if (kind) {
        path += sep + "kind=" + std::string(api::to_string(*kind));
    }
    auto body = call(bhttp::verb::delete_, path, {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::SettingsView> AdminClient::settings() {
    auto body = call(bhttp::verb::get, "settings", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_settings_view(*body), "ustawienia");
}

AdminResult<api::SettingsView> AdminClient::set_setting(const std::string& key, std::optional<int> value) {
    api::SettingsPatch patch;
    patch.changes.emplace(key, value);
    auto body = call(bhttp::verb::patch, "settings", api::to_json(patch), 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_settings_view(*body), "ustawienia");
}

AdminResult<api::SecretStatusList> AdminClient::secrets() {
    auto body = call(bhttp::verb::get, "secrets", "", 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_secret_status_list(*body), "sekrety");
}

AdminResult<void> AdminClient::set_secret(api::SecretName name, std::string value) {
    api::SecretPut put{std::move(value)};
    auto body =
        call(bhttp::verb::put, "secrets/" + std::string(api::to_string(name)), api::to_json(put), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::import_google_client(const std::filesystem::path& file) {
    constexpr std::size_t kMax = std::size_t{64} * 1024U;
    std::string text(kMax + 1, '\0');
    {
        std::ifstream in(file, std::ios::binary);
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
    }
    boost::system::error_code bad;
    const auto doc = text.size() > kMax ? boost::json::value{} : boost::json::parse(text, bad);
    std::string id;
    std::string secret;
    if (const auto* root = bad ? nullptr : doc.if_object()) {
        if (root->contains("installed")) {
            return fail(
                422,
                "To klient typu „Aplikacja komputerowa”, a strona wymaga typu „Aplikacja internetowa”. "
                "Plik zostaje bez zmian.");
        }
        const auto* v = root->if_contains("web");
        const auto* o = v != nullptr ? v->if_object() : nullptr;
        const auto* i = o != nullptr ? o->if_contains("client_id") : nullptr;
        const auto* s = o != nullptr ? o->if_contains("client_secret") : nullptr;
        if (i != nullptr && s != nullptr && i->is_string() && s->is_string()) {
            id = i->as_string();
            secret = s->as_string();
        }
    }
    if (id.empty() || secret.empty()) {
        return fail(422,
                    "To nie jest plik klienta OAuth z Google Cloud (brak client_id lub client_secret). "
                    "Plik zostaje bez zmian.");
    }
    for (auto& [name, value] : {std::pair{api::SecretName::google_client_id, id},
                                std::pair{api::SecretName::google_client_secret, secret}}) {
        if (auto r = set_secret(name, value); !r) {
            return r;
        }
    }
    // Zera przed usunięciem: na SSD i przy kopiach w tle to tylko najlepsza dostępna próba.
    {
        std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
        out << std::string(text.size(), '\0') << std::flush;
    }
    std::error_code ec;
    if (!std::filesystem::remove(file, ec)) {
        return fail(422, "Dane Google zapisane, ale pliku nie udało się usunąć. Usuń go ręcznie.");
    }
    return {};
}

AdminResult<void> AdminClient::delete_secret(api::SecretName name) {
    auto body = call(bhttp::verb::delete_, "secrets/" + std::string(api::to_string(name)), "", 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::GogStatus> AdminClient::gog_status() {
    auto body = call(bhttp::verb::get, "gog/status", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_status(*body), "stan GOG");
}

AdminResult<api::GogLoginStart> AdminClient::gog_login_start() {
    auto body = call(bhttp::verb::post, "gog/login/start", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_login_start(*body), "logowanie GOG");
}

AdminResult<api::GogStatus> AdminClient::gog_login_finish(const std::string& login_id,
                                                          const std::string& redirect_url) {
    auto body = call(bhttp::verb::post, "gog/login/finish",
                     api::to_json(api::GogLoginFinish{login_id, redirect_url, std::nullopt}), 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_status(*body), "stan GOG");
}

AdminResult<api::JobsCreated> AdminClient::gog_sync(api::ServerJobKind job) {
    auto body =
        call(bhttp::verb::post, "gog/sync", api::to_json(api::GogSyncRequest{job, std::nullopt}), 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_jobs_created(*body), "zadania GOG");
}

AdminResult<void> AdminClient::gog_game_action(const std::string& product_id, std::string_view action) {
    auto body = call(bhttp::verb::post, "gog/games/" + product_id + "/" + std::string(action), {},
                     action == "delete" ? 204 : 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::gog_disconnect() {
    auto body = call(bhttp::verb::delete_, "gog/account", {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::vector<api::LibraryRoot>> AdminClient::library_roots() {
    auto body = call(bhttp::verb::get, "library-roots", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto list = parsed(api::parse_library_root_list(*body), "korzenie");
    if (!list) {
        return std::unexpected(std::move(list.error()));
    }
    return std::move(list->items);
}

AdminResult<api::LibraryRoot> AdminClient::create_library_root(api::LibraryRootKind kind, std::string path) {
    api::LibraryRootCreate req;
    req.kind = kind;
    req.path = std::move(path);
    auto body = call(bhttp::verb::post, "library-roots", api::to_json(req), 201);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_library_root(*body), "korzeń");
}

AdminResult<api::GogVerifyStatus> AdminClient::gog_verify_status() {
    auto body = call(bhttp::verb::get, "gog/verify", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_verify_status(*body), "weryfikacja");
}

AdminResult<api::GogGameList> AdminClient::gog_games() {
    auto body = call(bhttp::verb::get, "gog/games", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_game_list(*body), "lista gier GOG");
}

AdminResult<std::optional<std::string>> AdminClient::gog_logo(const std::string& product_id) {
    auto body = call(bhttp::verb::get, "gog/games/" + product_id + "/logo", {}, 200);
    if (!body) {
        if (body.error().status == 404) {
            return std::nullopt;
        }
        return std::unexpected(std::move(body.error()));
    }
    return std::optional(std::move(*body));
}

AdminResult<api::GogExtrasFolder> AdminClient::gog_extras_folder() {
    auto body = call(bhttp::verb::get, "gog/extras-folder", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_extras_folder(*body), "folder extras");
}

AdminResult<api::GogExtrasFolder> AdminClient::set_gog_extras_folder(std::optional<std::string> path) {
    auto body =
        call(bhttp::verb::put, "gog/extras-folder", api::to_json(api::GogExtrasFolder{std::move(path)}), 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_extras_folder(*body), "folder extras");
}

AdminResult<api::GogExtraList> AdminClient::gog_extras() {
    auto body = call(bhttp::verb::get, "gog/extras", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_gog_extra_list(*body), "lista extras GOG");
}

AdminResult<void> AdminClient::set_gog_extra_decision(const std::string& product_id,
                                                      const std::string& extra_id, bool download) {
    auto body = call(bhttp::verb::put, "gog/games/" + product_id + "/extras/" + extra_id,
                     api::to_json(api::GogExtraDecision{download}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::AdminEmulatorList> AdminClient::emulators() {
    auto body = call(bhttp::verb::get, "emulators", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_admin_emulator_list(*body), "lista emulatorów");
}

AdminResult<void> AdminClient::approve_emulator(const std::string& id, std::int64_t release_id,
                                                const std::string& sha256) {
    auto body =
        call(bhttp::verb::post, "emulators/" + id + "/releases/" + std::to_string(release_id) + "/approve",
             api::to_json(api::ReleaseApprove{sha256}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::emulator_action(const std::string& id, std::int64_t release_id,
                                               std::string_view action) {
    auto body = call(
        bhttp::verb::post,
        "emulators/" + id + "/releases/" + std::to_string(release_id) + "/" + std::string(action), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::SystemEmulatorList> AdminClient::platforms() {
    auto body = call(bhttp::verb::get, "systems/emulators", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_system_emulator_list(*body), "lista platform");
}

AdminResult<void> AdminClient::set_platform_emulator(const std::string& system_id,
                                                     const std::optional<api::EmulatorChoice>& choice) {
    auto body = call(bhttp::verb::put, "systems/" + system_id + "/emulator",
                     api::to_json(api::EmulatorChoiceRequest{choice}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::scan_platform(const std::string& system_id) {
    auto body = call(bhttp::verb::post, "systems/" + system_id + "/scan", {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::update_core(const std::string& core) {
    auto body = call(bhttp::verb::post, "emulators/cores/" + core + "/update", {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::AdminUnused> AdminClient::unused() {
    auto body = call(bhttp::verb::get, "unused", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_admin_unused(*body), "nieużywane pliki");
}

AdminResult<void> AdminClient::delete_unused() {
    auto body = call(bhttp::verb::post, "unused/delete", {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::AdminBackup> AdminClient::backup() {
    auto body = call(bhttp::verb::get, "backup", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_admin_backup(*body), "kopie zapasowe");
}

AdminResult<void> AdminClient::run_backup() {
    auto body = call(bhttp::verb::post, "backup", {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::set_backup_folder(std::optional<std::string> path) {
    auto body =
        call(bhttp::verb::put, "backup/folder", api::to_json(api::GogExtrasFolder{std::move(path)}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::AdminBios> AdminClient::bios() {
    auto body = call(bhttp::verb::get, "bios", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_admin_bios(*body), "BIOS-y");
}

AdminResult<void> AdminClient::set_bios_folder(std::optional<std::string> path) {
    auto body =
        call(bhttp::verb::put, "bios/folder", api::to_json(api::GogExtrasFolder{std::move(path)}), 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::forget_missing(std::int64_t root_id) {
    auto body =
        call(bhttp::verb::post, "library-roots/" + std::to_string(root_id) + "/forget-missing", {}, 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::scan_library_root(std::int64_t root_id) {
    auto body = call(bhttp::verb::post, "library-roots/" + std::to_string(root_id) + "/scan", {}, 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<void> AdminClient::delete_library_root(std::int64_t root_id) {
    auto body = call(bhttp::verb::delete_, "library-roots/" + std::to_string(root_id), {}, 204);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<std::string> AdminClient::reload_server() {
    auto body = call(bhttp::verb::post, "server/reload", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return std::string("Przeładowano konfigurację serwera");
}

AdminResult<api::ServerListen> AdminClient::server_listen() {
    auto body = call(bhttp::verb::get, "server/listen", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_server_listen(*body), "adres serwera");
}

AdminResult<api::ServerListen> AdminClient::set_server_listen(const api::ServerListenChange& change) {
    auto body = call(bhttp::verb::put, "server/listen", api::to_json(change), 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_server_listen(*body), "adres serwera");
}

AdminResult<void> AdminClient::restart_server() {
    auto body = call(bhttp::verb::post, "server/restart", {}, 202, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<api::ServerUpdate> AdminClient::server_update() {
    auto body = call(bhttp::verb::get, "server/update", {}, 200);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return parsed(api::parse_server_update(*body), "wersja serwera");
}

AdminResult<void> AdminClient::install_server_update() {
    auto body = call(bhttp::verb::post, "server/update", {}, 202);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return {};
}

AdminResult<ipc::PipeClient::Events> AdminClient::open_events() {
    auto c = ipc::PipeClient::connect(pipe_, image_, kConnectTimeout);
    if (!c) {
        return fail(0, c.error().message);
    }
    auto ev = c->open_events();
    if (!ev) {
        return fail(0, ev.error().message);
    }
    return std::move(*ev);
}

}  // namespace es::admin
