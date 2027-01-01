// Rejestracja urządzenia i sesja klienta przeciw prawdziwemu es-server w procesie testu (ADR 0006, ADR 0014).
#include "server_fixture.hpp"

#include "es/cli/app/vault_sync.hpp"
#include "es/crypto/base64.hpp"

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

TEST_CASE("A4-12: parowanie kolejnego urzadzenia przez /me/enroll-codes przenosi klucz sejfu",
          "[fast][client]") {
    Fixture f;
    auto id = enrolled(f);
    id.endpoints.front().port = f.port();
    app::Session session1(id, quick());
    const auto token1 = session1.access_token();
    REQUIRE(token1.has_value());
    const app::VaultOwner owner{id.server_id, session1.user_id()};

    // Pierwsze urządzenie zakłada sejf z kluczem SteamGridDB.
    app::VaultRecords records;
    records.emplace("art.steamgriddb", es::storage::SecretValue("sgdb-sekret-123"));
    const auto code = app::make_recovery_code().value();
    const auto created_vault = app::create_vault(owner, code.reveal(), records).value();
    const auto put_res = session1.send(net::Request{bhttp::verb::put, "/api/v1/me/secret-vault",
                                                    es::api::to_json(created_vault.vault), std::nullopt});
    REQUIRE(put_res.has_value());
    REQUIRE(put_res->result() == bhttp::status::no_content);

    // Pierwsze urządzenie tworzy kod parowania z zaszyfrowanym kluczem sejfu.
    es::crypto::SecretKey pairing_key{};
    pairing_key.bytes.fill(0x5a);
    const auto transfer = app::seal_vault_transfer(owner, pairing_key, created_vault.key).value();
    const auto res =
        session1.send(net::Request{bhttp::verb::post, "/api/v1/me/enroll-codes",
                                   es::api::to_json(es::api::UserEnrollCodeCreate{transfer}), std::nullopt});
    REQUIRE(res.has_value());
    REQUIRE(res->result() == bhttp::status::created);
    const auto created = es::api::parse_enroll_code_created(res->body()).value();

    // Zapis oczekującego transferu przeżywa restart w SecretStore.
    auto keys = es::storage::SecretStore::open(f.dir.path / "keys.bin").value();
    const app::PendingVaultTransfer pending{pairing_key, transfer};
    REQUIRE(app::save_pending_transfer(keys, owner, pending));
    const auto loaded_pending = app::load_pending_transfer(keys, owner);
    REQUIRE(loaded_pending.has_value());
    CHECK(loaded_pending->pairing_key.bytes == pairing_key.bytes);
    CHECK(loaded_pending->box == transfer);
    REQUIRE(app::clear_pending_transfer(keys));
    CHECK_FALSE(app::load_pending_transfer(keys, owner).has_value());

    // Drugie żądanie klienta unieważnia poprzedni niewykorzystany kod parowania tego konta.
    const auto res2 =
        session1.send(net::Request{bhttp::verb::post, "/api/v1/me/enroll-codes",
                                   es::api::to_json(es::api::UserEnrollCodeCreate{transfer}), std::nullopt});
    REQUIRE(res2.has_value());
    REQUIRE(res2->result() == bhttp::status::created);
    const auto created2 = es::api::parse_enroll_code_created(res2->body()).value();

    {
        auto old_target =
            app::parse_enroll_uri("esn-enroll:?host=127.0.0.1&port=" + std::to_string(f.port()) +
                                  "&code=" + created.code + "&fp=" + f.server->spki_sha256())
                .value();
        app::EnrollOptions o_old;
        o_old.http = quick();
        CHECK(app::enroll_with_vault(old_target, {"", "", "Stary"}, o_old).error().code ==
              app::ClientErrc::rejected);
    }

    // Drugie urządzenie paruje się samym kodem + vk z QR i automatycznie otwiera sejf.
    const std::string uri = "esn-enroll:?host=127.0.0.1&port=" + std::to_string(f.port()) +
                            "&code=" + created2.code + "&fp=" + f.server->spki_sha256() +
                            "&vk=" + es::crypto::base64url_encode(pairing_key.bytes);
    auto target = app::parse_enroll_uri(uri).value();
    REQUIRE(target.vault_key.has_value());
    app::EnrollOptions o;
    o.http = quick();
    const auto enrolled2 = app::enroll_with_vault(target, {"", "", "Tablet"}, o);
    REQUIRE(enrolled2.has_value());
    REQUIRE(enrolled2->vault_transfer.has_value());

    app::Session session2(enrolled2->identity, quick());
    REQUIRE(session2.access_token().has_value());
    const app::VaultState empty_state{
        {enrolled2->identity.server_id, session2.user_id()}, std::nullopt, std::nullopt, false, {}, {}, {}};
    const auto synced =
        app::join_vault_with_transfer(session2, empty_state, *target.vault_key, *enrolled2->vault_transfer);
    REQUIRE(synced.has_value());
    CHECK(synced->status == app::VaultStatus::on);
    REQUIRE(synced->records.contains("art.steamgriddb"));
    CHECK(synced->records.at("art.steamgriddb").reveal() == "sgdb-sekret-123");

    // A4-13: automatyczne przekazanie klucza sejfu między urządzeniami po zwykłym parowaniu.
    auto id3 = enrolled(f);
    id3.endpoints.front().port = f.port();
    app::Session session3(id3, quick());
    REQUIRE(session3.access_token().has_value());
    const app::VaultState state3{
        {id3.server_id, session3.user_id()}, std::nullopt, std::nullopt, false, {}, {}, {}};
    std::optional<es::crypto::X25519Keypair> kp3;
    const auto locked3 = app::relay_vault_keys(session3, state3, kp3);
    REQUIRE(locked3.has_value());
    CHECK(locked3->status == app::VaultStatus::locked);
    REQUIRE(kp3.has_value());

    // Odblokowane urządzenie 1 przekazuje klucz dla urządzenia 3.
    const app::VaultState state1{owner, created_vault.key, created_vault.vault, false, {}, {}, records};
    std::optional<es::crypto::X25519Keypair> kp1;
    const auto granted1 = app::relay_vault_keys(session1, state1, kp1);
    REQUIRE(granted1.has_value());
    CHECK(granted1->status == app::VaultStatus::on);

    // Urządzenie 3 odbiera i podwójnie weryfikuje klucz sejfu.
    const auto unlocked3 = app::relay_vault_keys(session3, state3, kp3);
    REQUIRE(unlocked3.has_value());
    CHECK(unlocked3->status == app::VaultStatus::on);
    CHECK_FALSE(kp3.has_value());
    REQUIRE(unlocked3->records.contains("art.steamgriddb"));
    CHECK(unlocked3->records.at("art.steamgriddb").reveal() == "sgdb-sekret-123");
}
