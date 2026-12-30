// Rejestracja urządzenia i sesja klienta przeciw prawdziwemu es-server w procesie testu (ADR 0006, ADR 0014).
#include "server_fixture.hpp"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

using namespace es::cli;
using namespace es_cli_test;

TEST_CASE("Klient: enroll_uri z panelu - host, port, kod i pin", "[fast][client]") {
    const auto t = app::parse_enroll_uri("esn-enroll:?host=emustart.lan&port=8443&code=0123456789ABC&fp=" +
                                         std::string(64, 'a'));
    REQUIRE(t.has_value());
    CHECK(t->host == "emustart.lan");
    CHECK(t->endpoints == std::vector<infra::ServerEndpoint>{{"emustart.lan", 8443}});
    CHECK(t->code == "0123456789ABC");
    CHECK(t->spki_sha256 == std::string(64, 'a'));
    const std::string fp = "&fp=" + std::string(64, 'a');
    CHECK(app::parse_enroll_uri(
              "esn-enroll:?host=10.0.0.2&port=8443&alt=100.64.0.1:8443&alt=[fd00::1]:9&web=gry.example.org" +
              fp)
              ->endpoints ==
          std::vector<infra::ServerEndpoint>{
              {"10.0.0.2", 8443}, {"100.64.0.1", 8443}, {"fd00::1", 9}, {"gry.example.org", 443, true}});
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=1&alt=10.0.0.2" + fp).has_value());
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=1&web=a&web=b" + fp).has_value());
    CHECK_FALSE(app::parse_enroll_uri("https://emustart.lan/?code=x").has_value());
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=8443&code=X").has_value());  // bez pinu
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=0&fp=" + std::string(64, 'a')).has_value());
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=1&fp=" + std::string(64, 'A')).has_value());
    CHECK_FALSE(
        app::parse_enroll_uri("esn-enroll:?host=h&port=1&evil=1&fp=" + std::string(64, 'a')).has_value());
}

TEST_CASE("Klient: rejestracja kodem, device.bin, sesja i zadanie z tokenem", "[fast][client]") {
    Fixture f;
    const auto created = f.code();
    auto target = app::parse_enroll_uri(created.enroll_uri).value();
    target.endpoints.front().port = f.port();
    REQUIRE(target.spki_sha256 == f.server->spki_sha256());

    app::EnrollOptions o;
    o.http = quick();
    const auto id = app::enroll(target, {"alice", kHaslo, "Laptop"}, o);
    REQUIRE(id.has_value());
    CHECK(id->server_id == f.server->server_id());
    CHECK(id->device_token.starts_with("esd_"));

    // Tożsamość przechodzi przez device.bin bez zmian.
    const auto root = infra::ClientRoot::open(f.dir.path / "klient").value();
    REQUIRE(infra::save_device(root.device_file(), *id).has_value());
    app::Session session(infra::load_device(root.device_file()).value(), quick());
    const auto res = session.send({bhttp::verb::get, "/api/v1/library", {}, std::nullopt});
    REQUIRE(res.has_value());
    CHECK(res->result() == bhttp::status::ok);

    // Ten sam kod drugi raz nie działa.
    CHECK(app::enroll(target, {"alice", kHaslo, "Drugi"}, o).error().code == app::ClientErrc::rejected);

    // Nowy kod bez loginu i hasła wystarcza (6b-16).
    target.code = f.code().code;
    CHECK(app::enroll(target, {"", "", "Trzeci"}, o).has_value());

    // Rezygnacja przed wysłaniem: kod zostaje nieużyty.
    target.code = f.code().code;
    o.cancelled = [] { return true; };
    CHECK(app::enroll(target, {"", "", "Czwarty"}, o).error().code == app::ClientErrc::cancelled);
    o.cancelled = nullptr;
    CHECK(app::enroll(target, {"", "", "Czwarty"}, o).has_value());
}

TEST_CASE("Klient: zgloszenie bez kodu zatwierdzone w panelu, odrzucone i zle haslo", "[fast][client]") {
    Fixture f;
    const auto created = f.code();  // tylko po pin i adres
    auto target = app::parse_enroll_uri(created.enroll_uri).value();
    target.endpoints.front().port = f.port();
    target.code.reset();

    app::EnrollOptions o;
    o.http = quick();
    o.sleep = [&f](std::chrono::seconds) {  // administrator decyduje, gdy klient czeka
        const auto list =
            api::parse_enroll_request_list(f.call(bhttp::verb::get, "enroll-requests").body()).value();
        if (!list.items.empty()) {
            REQUIRE(f.call(bhttp::verb::post,
                           "enroll-requests/" + std::to_string(list.items[0].id) + "/decision",
                           R"({"allow":true})")
                        .result() == bhttp::status::no_content);
        }
    };
    int waiting = 0;
    o.waiting = [&] { ++waiting; };
    const auto approved = app::enroll(target, {"alice", kHaslo, "Telewizor"}, o);
    REQUIRE(approved.has_value());
    CHECK(waiting == 1);
    CHECK(approved->device_token.starts_with("esd_"));

    o.sleep = [&f](std::chrono::seconds) {
        const auto list =
            api::parse_enroll_request_list(f.call(bhttp::verb::get, "enroll-requests").body()).value();
        if (!list.items.empty()) {
            (void)f.call(bhttp::verb::post,
                         "enroll-requests/" + std::to_string(list.items[0].id) + "/decision",
                         R"({"allow":false})");
        }
    };
    CHECK(app::enroll(target, {"alice", kHaslo, "Konsola"}, o).error().code == app::ClientErrc::denied);

    // Rezygnacja w czasie czekania: nie ma już pytania, które odebrałoby zgodę.
    bool stop = false;
    app::EnrollOptions leaving;
    leaving.http = quick();
    leaving.cancelled = [&] { return stop; };
    leaving.sleep = [&](std::chrono::seconds) { stop = true; };
    CHECK(app::enroll(target, {"alice", kHaslo, "Tablet"}, leaving).error().code ==
          app::ClientErrc::cancelled);
    CHECK(app::enroll(target, {"alice", "zle-haslo-zle-haslo", "X"}, o).error().code ==
          app::ClientErrc::rejected);

    auto wrong_pin = target;
    wrong_pin.spki_sha256 = std::string(64, 'c');
    CHECK(app::enroll(wrong_pin, {"alice", kHaslo, "X"}, o).error().code == app::ClientErrc::pin_mismatch);
}

TEST_CASE("Klient: sesja odnawia token przed koncem godziny i po uniewaznieniu urzadzenia przestaje dzialac",
          "[fast][client]") {
    Fixture f;
    auto target = app::parse_enroll_uri(f.code().enroll_uri).value();
    target.endpoints.front().port = f.port();
    app::EnrollOptions o;
    o.http = quick();
    const auto id = app::enroll(target, {"alice", kHaslo, "Laptop"}, o).value();

    auto now = std::chrono::steady_clock::now();
    app::Session session(id, quick(), [&now] { return now; });
    const std::string first = session.access_token().value();
    CHECK(session.access_token().value() == first);  // z pamięci
    now += std::chrono::minutes(59) + std::chrono::seconds(1);
    const std::string second = session.access_token().value();
    CHECK(second != first);

    REQUIRE(f.call(bhttp::verb::delete_, "devices/" + std::to_string(id.device_id)).result() ==
            bhttp::status::no_content);
    const auto after = session.send({bhttp::verb::get, "/api/v1/library", {}, std::nullopt});
    REQUIRE_FALSE(after.has_value());
    CHECK(after.error().code == app::ClientErrc::rejected);
}

TEST_CASE("A2-4: odnowienie sesji przy zajetym serwerze powtarza sie najwyzej raz", "[client]") {
    Fixture f({}, 600, true, 3);
    auto id = enrolled(f);
    id.endpoints.front().port = f.server->bound().back().port();
    app::Session busy(id);
    const net::Request library{bhttp::verb::get, "/api/v1/library", {}, std::nullopt};
    std::atomic<bool> full{false};
    int most = 0;
    {
        std::vector<std::jthread>
            crowd;  // licznik serwera żyje tyle, co otwarte połączenia, więc tłok jest równoległy
        for (int t = 0; t < 3; ++t) {
            crowd.emplace_back([&](const std::stop_token& stop) {
                while (!stop.stop_requested()) {
                    const auto res = busy.send(library, app::Session::Busy::yield);
                    full = full || (res && res->result_int() == 429);
                }
            });
        }
        for (int i = 0; i < 40; ++i) {
            int pauses = 0;
            net::HttpsOptions http;
            http.sleep = [&](std::chrono::milliseconds) { ++pauses; };
            app::Session session(id, http);
            static_cast<void>(session.access_token());
            most = std::max(most, pauses);
        }
    }
    CHECK(full);
    CHECK(most == 1);
}

TEST_CASE("A2-1: zapytanie gracza czeka na wolne miejsce, gdy serwer ogranicza liczbe zapytan", "[client]") {
    Fixture f({}, 600, true);
    auto id = enrolled(f);
    id.endpoints.front().port = f.server->bound().back().port();
    app::Session session(id);  // prawdziwe czekanie: okno serwera trwa sekunde
    const net::Request library{bhttp::verb::get, "/api/v1/library", {}, std::nullopt};

    // Trzy polaczenia naraz, wiecej zapytan niz serwer przyjmuje na sekunde: jak czesci pliku gry.
    std::atomic<int> refused{0};
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < 3; ++t) {
            threads.emplace_back([&] {
                for (int i = 0; i < 20; ++i) {
                    if (const auto res = session.send(library); !res || res->result_int() != 200) {
                        ++refused;
                    }
                }
            });
        }
    }
    CHECK(refused == 0);
}
