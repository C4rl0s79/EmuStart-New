// AdminClient przeciw prawdziwemu es-server w procesie testu (panel lokalny po named pipe, ADR 0019).
#include "server_fixture.hpp"

#include "es/admin/admin_client.hpp"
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

TEST_CASE("AdminClient: przejecie archiwum GogGui - start i stan", "[fast][admin]") {
    Fixture f;
    auto c = admin::AdminClient::connect(f.pipe, ipc::current_process_image());
    REQUIRE(c.has_value());
    CHECK(c->gog_adopt_status().error().status == 404);
    const auto dir =
        std::filesystem::temp_directory_path() / ("es_adopt_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir / "_depots");
    std::ofstream(dir / "_depots" / "archive.json") << R"({"format":"goggui-depot-archive","version":1})";
    const std::u8string u = (dir / "_depots").u8string();
    const auto root = c->create_library_root(api::LibraryRootKind::gog, std::string(u.begin(), u.end()));
    REQUIRE(root.has_value());
    const auto started = c->start_gog_adopt(root->id);
    REQUIRE(started.has_value());
    CHECK(started->root_id == root->id);
    CHECK(c->gog_adopt_status().value().root_id == root->id);  // dalsze fazy idą w tle (test gog_adopt)
    // Weryfikacja magazynu GOG (5b-4a): stan i ręczne zadanie.
    const auto verify = c->gog_verify_status();
    REQUIRE(verify.has_value());
    CHECK(verify->chunks_total == 0);
    CHECK_FALSE(verify->scanned_at.has_value());
    CHECK(c->start_job(api::ServerJobKind::gog_verify).value().kind == api::ServerJobKind::gog_verify);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
