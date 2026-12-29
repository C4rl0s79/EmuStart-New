// AdminClient przeciw prawdziwemu es-server w procesie testu (panel lokalny po named pipe, ADR 0019).
#include "server_fixture.hpp"

#include "es/admin/admin_client.hpp"
#include "es/admin/refresh_gate.hpp"
#include "es/api/events.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

using namespace es_cli_test;
namespace admin = es::admin;
namespace app = es::cli::app;

TEST_CASE("AdminClient: konta, kody, zgloszenia, urzadzenia, zadania, ustawienia i zdarzenia",
          "[fast][admin]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());

    // Konta: alice z fixture, nowe konto i wyłączenie.
    const auto bob = c->create_user({"bob", kHaslo, api::UserRole::user, std::nullopt});
    REQUIRE(bob.has_value());
    auto users = c->users().value();
    CHECK(users.size() == 2);
    REQUIRE(c->set_disabled(bob->id, true).has_value());
    CHECK(c->users().value().back().disabled_at.has_value());
    const auto dup = c->create_user({"bob", kHaslo, api::UserRole::user, std::nullopt});
    REQUIRE_FALSE(dup.has_value());
    CHECK(dup.error().status == 409);

    // Kody: nowy z linkiem, lista, unieważnienie.
    const auto code = c->create_enroll_code(1).value();
    CHECK(code.enroll_uri.starts_with("esn-enroll:"));
    CHECK(c->enroll_codes().value().size() == 1);
    REQUIRE(c->revoke_enroll_code(code.id).has_value());

    // Strona serwera: bez public.tunnel_host wyłączona, zaproszenie odrzucone.
    CHECK(c->web_state().value() == api::WebAdminState{});
    CHECK(c->create_web_invite({"jan@example.com", std::nullopt}).error().status == 409);
    CHECK(c->delete_web_invite(1).error().status == 404);
    CHECK(c->unlink_google(1).error().status == 404);

    // Zdarzenia w osobnym połączeniu; zgłoszenie bez kodu, decyzja przez AdminClient.
    auto events = c->open_events();
    REQUIRE(events.has_value());
    auto target = app::parse_enroll_uri(c->create_enroll_code(1).value().enroll_uri).value();
    target.endpoints.front().port = f.port();
    target.code.reset();
    app::EnrollOptions o;
    o.http = quick();
    // Decyzja dopiero po zdarzeniu w kanale panelu: tak działa okno (zdarzenie → lista → przycisk).
    bool saw = false;
    o.sleep = [&](std::chrono::seconds) {
        for (int i = 0; i < 50 && !saw; ++i) {
            auto text = events->read(std::chrono::milliseconds(200)).value();
            saw = text && std::holds_alternative<api::EnrollRequestedEvent>(
                              api::parse_event_frame(*text, api::kMaxServerFrame).value().data);
        }
        const auto pending = c->enroll_requests().value();
        if (!pending.empty()) {
            REQUIRE(c->decide(pending.front().id, true).has_value());
        }
    };
    REQUIRE(app::enroll(target, {"alice", kHaslo, "Laptop"}, o).has_value());
    CHECK(saw);

    // Urządzenia: unieważnienie zarejestrowanego.
    const auto devs = c->devices().value();
    REQUIRE(devs.size() == 1);
    REQUIRE(c->revoke_device(devs.front().id).has_value());
    CHECK(c->devices().value().front().state == api::DeviceState::revoked);

    // Zadania: gc (nowe albo czekające), pauza.
    const auto job = c->start_job(api::ServerJobKind::gc).value();
    CHECK(job.kind == api::ServerJobKind::gc);
    CHECK_FALSE(c->jobs().value().empty());
    if (job.state != api::ServerJobState::paused) {
        // gc rusza od razu i na pustym magazynie może skończyć przed pauzą: wtedy 409 i zadanie zakończone.
        const auto paused = c->job_action(job.id, api::ServerJobAction::pause);
        if (paused) {
            CHECK(paused->state == api::ServerJobState::paused);
        } else {
            CHECK(paused.error().status == 409);
            const auto all = c->jobs().value();
            const auto it = std::ranges::find(all, job.id, &api::Job::id);
            REQUIRE(it != all.end());
            CHECK(it->state == api::ServerJobState::completed);
        }
    }

    // Ustawienia: zmiana, odrzucenie spoza zakresu, przywrócenie domyślnej.
    CHECK(c->set_setting("gog.check_interval", 3).value().values.at("gog.check_interval") == 3);
    CHECK(c->set_setting("gog.check_interval", 99).error().status == 422);
    CHECK(c->set_setting("gog.check_interval", std::nullopt).value().values.at("gog.check_interval") == 7);
}

TEST_CASE("AdminClient: konto GOG bez polaczenia z GOG", "[fast][admin][gog]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());

    CHECK(c->gog_status().value().state == api::GogAccountState::disconnected);
    const auto start = c->gog_login_start().value();
    CHECK(start.auth_url.starts_with("https://auth.gog.com/"));
    CHECK(start.login_id.size() == 22);
    // Adres spoza embed.gog.com odrzucony przed jakimkolwiek żądaniem do GOG; komunikat bez wklejonego
    // adresu.
    const auto bad = c->gog_login_finish(start.login_id, "https://example.com/?code=tajny-kod-123");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().status / 100 == 4);
    CHECK(bad.error().message.find("tajny-kod-123") == std::string::npos);
    // Bez konta: synchronizacja → 409 gog_auth_required; odłączenie zawsze 204.
    CHECK(c->gog_sync(api::ServerJobKind::gog_library_refresh).error().status == 409);
    REQUIRE(c->gog_disconnect().has_value());
}

TEST_CASE("AdminClient: plik klienta Google - zapis i zniszczenie, bledny zostaje", "[fast][admin]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());
    const auto file = std::filesystem::temp_directory_path() /
                      ("es_google_" + std::to_string(std::random_device{}()) + ".json");
    const auto write = [&](std::string_view text) { std::ofstream(file, std::ios::binary) << text; };
    const auto is_set = [&](api::SecretName name) {
        const auto list = c->secrets().value();
        return std::ranges::any_of(list.items, [&](const auto& s) { return s.name == name && s.set; });
    };
    CHECK(c->import_google_client(file).error().status == 422);  // nie ma pliku
    for (const char* bad : {"{", "[]", R"({"web":{"client_id":"tajne-id"}})",
                            R"({"installed":{"client_id":"tajne-id","client_secret":"s"}})"}) {
        write(bad);
        const auto r = c->import_google_client(file);
        REQUIRE_FALSE(r.has_value());
        CHECK_FALSE(r.error().message.contains("tajne-id"));
        CHECK(std::filesystem::exists(file));
    }
    CHECK_FALSE(is_set(api::SecretName::google_client_id));

    write(R"({"web":{"client_id":"id.apps.googleusercontent.com","client_secret":"sekret","auth_uri":"x"}})");
    REQUIRE(c->import_google_client(file).has_value());
    CHECK(is_set(api::SecretName::google_client_id));
    CHECK(is_set(api::SecretName::google_client_secret));
    CHECK_FALSE(std::filesystem::exists(file));

    // Serwer odrzuca wartość: jedyna kopia zostaje nietknięta.
    const std::string big =
        R"({"web":{"client_id":")" + std::string(20000, 'x') + R"(","client_secret":"s"}})";
    write(big);
    CHECK_FALSE(c->import_google_client(file).has_value());
    CHECK(std::filesystem::file_size(file) == big.size());
    std::filesystem::remove(file);
}

TEST_CASE("AdminClient: korzenie biblioteki", "[fast][admin]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());
    const auto dir =
        std::filesystem::temp_directory_path() / ("es_roots_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    const std::u8string u = dir.u8string();
    const auto root = c->create_library_root(api::LibraryRootKind::roms, std::string(u.begin(), u.end()));
    REQUIRE(root.has_value());
    CHECK(c->library_roots().value().size() == 1);
    CHECK(c->create_library_root(api::LibraryRootKind::gog, "C:/Windows").error().status == 422);
    REQUIRE(c->delete_library_root(root->id).has_value());
    CHECK(c->library_roots().value().empty());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("AdminClient: weryfikacja magazynu GOG - bez magazynu 404, zadanie reczne", "[fast][admin]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());
    CHECK(c->gog_verify_status().error().status == 404);
    CHECK(c->start_job(api::ServerJobKind::gog_verify).value().kind == api::ServerJobKind::gog_verify);
}

TEST_CASE("8-110: ciche odswiezenia sekcji nie narastaja przy wolnym serwerze", "[fast][admin]") {
    admin::RefreshGate gate;
    CHECK(gate.start("jobs", false));
    for (int i = 0; i < 10; ++i) {
        CHECK_FALSE(gate.start("jobs", false));
    }
    CHECK(gate.start("roots", false));  // inna sekcja nie czeka
    CHECK_FALSE(gate.done("jobs"));
    CHECK(gate.start("jobs", false));
    CHECK_FALSE(gate.start("jobs", true));  // koniec zadania w trakcie odświeżania nie przepada
    CHECK_FALSE(gate.start("jobs", false));
    CHECK(gate.done("jobs"));
    CHECK(gate.start("jobs", false));
    CHECK_FALSE(gate.done("jobs"));
}
