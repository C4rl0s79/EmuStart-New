// LibrarySync i kanał zdarzeń przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.1, events.md
// §4). Gry dopisuje drugie połączenie SQLite do bazy serwera przez `LibraryStore` (jak skaner), więc hub
// widzi je w `change_log` tak samo jak zmiany z produkcji.
#include "server_fixture.hpp"

#include "es/cli/app/collections.hpp"
#include "es/cli/app/library_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/srv/infra/library_store.hpp"

#include <chrono>

using namespace es::cli;
using namespace es_cli_test;
namespace srv = es::srv;

namespace {

struct ServerLibrary {
    es::db::Database db;
    srv::infra::LibraryStore store{db};

    explicit ServerLibrary(Fixture& f) : db(open_server_db(f)) {}  // jak publish()

    int next_pid = 100;
    // Numer wewnętrzny serwera; klucz gry dla klienta = `key(id)`.
    std::int64_t add(const std::string& title) {
        srv::domain::Game g;
        g.title = title;
        g.sort_title = title;
        return store.save_game(g, std::to_string(next_pid++)).value().id;
    }
    std::string key(std::int64_t id) { return store.find_game(id).value().value().key; }
    void rename(std::int64_t id, const std::string& title) {
        auto g = store.find_game(id).value().value();
        g.title = title;
        REQUIRE(store.save_game(g).has_value());
    }
    std::int64_t rev() { return store.server_rev().value(); }
};

struct Client {
    app::Session session;
    es::db::Database db;
    infra::LibraryCache cache{db};
    app::LibrarySync sync{session, cache};

    Client(Fixture& f, infra::DeviceIdentity id)
        : session(std::move(id), quick()), db(infra::open_client_db(f.dir.path / "client.sqlite").value()) {}
};

}  // namespace

TEST_CASE("LibrarySync: migawka, delta zmian i usuniec, reset przy obcym rev", "[fast][client]") {
    Fixture f;
    ServerLibrary lib(f);
    const auto a = lib.add("Alfa");
    const auto b = lib.add("Beta");
    lib.add("Gamma");
    Client c(f, enrolled(f));

    REQUIRE(c.sync.sync().value() == lib.rev());
    CHECK(c.cache.count().value() == 3);

    const std::string key_a = lib.key(a);
    const std::string key_b = lib.key(b);
    CHECK(key_b == "gog:101");
    lib.rename(b, "Beta II");
    REQUIRE(lib.store.delete_game(a).value());
    REQUIRE(c.sync.sync().value() == lib.rev());
    CHECK(c.cache.count().value() == 2);
    CHECK(c.cache.find(key_b).value()->title == "Beta II");
    CHECK_FALSE(c.cache.find(key_a).value().has_value());

    // `rev` spoza dziennika serwera (np. kopia z innej bazy) → serwer każe zacząć od nowa.
    REQUIRE(c.db.execute("UPDATE meta SET value = '999999' WHERE key = 'library_rev'").has_value());
    REQUIRE(c.sync.sync().value() == lib.rev());
    CHECK(c.cache.count().value() == 2);

    // 8-101: baza serwera przywrócona z kopii: numer poniżej `library.min_rev` też daje całość, także
    // strumieni obok.
    REQUIRE(lib.db
                .execute("INSERT OR REPLACE INTO settings(key, value) SELECT 'library.min_rev', MAX(rev) "
                         "FROM change_log")
                .has_value());
    REQUIRE(c.db.execute("UPDATE meta SET value = '1' WHERE key = 'library_rev'").has_value());
    REQUIRE(c.db.execute("INSERT OR REPLACE INTO meta(key, value) VALUES('series_rev', '7')").has_value());
    REQUIRE(c.sync.sync().value() == lib.rev());
    CHECK(c.cache.count().value() == 2);
    CHECK_FALSE(c.db.query_text("SELECT value FROM meta WHERE key = 'series_rev'").value().has_value());

    // 8-119: przed przyjęciem całości kopia wyborów gracza; bez niej lokalne dane zostają.
    {
        REQUIRE(c.db.execute("UPDATE meta SET value = '1' WHERE key = 'library_rev'").has_value());
        int copies = 0;
        bool works = false;
        app::LibrarySync guarded(c.session, c.cache, [&]() -> app::ClientResult<void> {
            ++copies;
            CHECK(c.cache.rev().value() == 1);  // jeszcze przed zmianą
            return works ? app::ClientResult<void>{}
                         : std::unexpected(app::ClientError{app::ClientErrc::storage, "pełny dysk"});
        });
        CHECK_FALSE(guarded.sync().has_value());
        CHECK(c.cache.rev().value() == 1);
        works = true;
        CHECK(guarded.sync().value() == lib.rev());
        CHECK(guarded.sync().value() == lib.rev());  // zwykła wymiana kopii nie robi
        CHECK(copies == 2);
    }

    // `hello` z mniejszym `server_rev` (baza serwera cofnięta) → migawka; równy → nic.
    api::HelloEvent hello;
    hello.server_id = f.server->server_id();
    hello.server_rev = lib.rev();
    CHECK(c.sync.on_hello(hello).value() == lib.rev());
    hello.server_rev = lib.rev() - 1;
    CHECK(c.sync.on_hello(hello).value() == lib.rev());

    // Delta z luką → pełna delta od lokalnego `rev`, nie zapis wprost.
    lib.add("Delta");
    api::LibraryDeltaEvent gap;
    gap.from_rev = lib.rev() + 5;
    gap.rev = lib.rev() + 6;
    CHECK(c.sync.on_delta(gap).value() == lib.rev());
    CHECK(c.cache.count().value() == 3);
}

TEST_CASE("Kanal zdarzen: hello synchronizuje, library.delta dopisuje gre, uniewaznienie konczy",
          "[fast][client]") {
    Fixture f;
    ServerLibrary lib(f);
    lib.add("Alfa");
    const auto id = enrolled(f);
    Client c(f, id);

    const auto& ident = c.session.identity();
    net::EventsClient events({{"127.0.0.1", f.port()}}, ident.spki_sha256, ident.host);
    REQUIRE(events.connect(c.session.access_token().value()).has_value());

    const auto pump_until = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            const auto r = app::pump_event(events, c.sync, std::chrono::milliseconds(200));
            INFO((r ? std::string("ok") : r.error().message));
            REQUIRE(r.has_value());
            REQUIRE(*r == app::EventsState::running);
        }
        return done();
    };
    CHECK(pump_until([&] { return c.cache.count().value() == 1; }));  // `hello` → migawka

    // Zmiana zaraz po `hello` (zwykle przed pierwszym taktem huba) też przychodzi deltą.
    lib.add("Beta");
    CHECK(pump_until([&] { return c.cache.count().value() == 2; }));  // `library.delta`
    CHECK(c.cache.rev().value() == lib.rev());

    // Wylogowany (albo wygasły) token kanału: 4001 to `token_expired`, nie unieważnienie; po odświeżeniu
    // tokenu nowe połączenie działa.
    REQUIRE(
        c.session.send(net::Request{bhttp::verb::post, "/api/v1/auth/logout", {}, std::nullopt}).has_value());
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        std::optional<app::ClientErrc> code;
        while (!code && std::chrono::steady_clock::now() < until) {
            const auto r = app::pump_event(events, c.sync, std::chrono::milliseconds(200));
            if (!r) {
                code = r.error().code;
            }
        }
        REQUIRE(code.has_value());
        CHECK(*code == app::ClientErrc::token_expired);
    }
    REQUIRE(c.session.refresh(std::nullopt).has_value());
    net::EventsClient again({{"127.0.0.1", f.port()}}, ident.spki_sha256, ident.host);
    REQUIRE(again.connect(c.session.access_token().value()).has_value());
    lib.add("Gamma");
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (c.cache.count().value() != 3 && std::chrono::steady_clock::now() < until) {
            const auto r = app::pump_event(again, c.sync, std::chrono::milliseconds(200));
            REQUIRE(r.has_value());
        }
        CHECK(c.cache.count().value() == 3);
    }

    REQUIRE(f.call(bhttp::verb::delete_, "devices/" + std::to_string(id.device_id)).result() ==
            bhttp::status::no_content);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    bool ended = false;
    while (!ended && std::chrono::steady_clock::now() < deadline) {
        const auto r = app::pump_event(again, c.sync, std::chrono::milliseconds(200));
        ended = (r && *r == app::EventsState::revoked) || (!r && r.error().code == app::ClientErrc::rejected);
    }
    CHECK(ended);
}

TEST_CASE("8-11: wydanie dolaczone do innej gry - lista, instalacja, kolekcja i tytul", "[fast][client]") {
    Fixture f;
    ServerLibrary lib(f);
    const auto main = lib.add("Sand");
    const auto other = lib.add("Sand II");
    REQUIRE(lib.db.execute("UPDATE games SET source = 'emu'").has_value());
    REQUIRE(lib.db.execute("UPDATE game_ext_ids SET source = 'emu', ext_id = 'snes:0000000000000' || ext_id")
                .has_value());
    const std::string key = lib.key(main);
    const std::string old = lib.key(other);
    Client c(f, enrolled(f));
    REQUIRE(c.sync.sync().has_value());
    CHECK(c.cache.count().value() == 2);
    REQUIRE_OK(app::set_collection(c.db, {"RPG", old, true}));
    REQUIRE(c.db.execute("INSERT INTO packages_installed(package_id, kind, state) VALUES('rom:7', 'rom', "
                         "'installed')")
                .has_value());
    auto bind = c.db.prepare(
        "INSERT INTO runtime_bindings(game_id, variant_id, rom_pkg, emulator_pkg) VALUES(?1, 7, 'rom:7', "
        "'emu:retroarch:nightly')");
    REQUIRE((bind && bind->bind_text(1, old) && bind->step()));

    REQUIRE(lib.db.execute("UPDATE games SET main_id = (SELECT min(id) FROM games) WHERE title = 'Sand II'")
                .has_value());
    REQUIRE(lib.store.log_game(other, true).has_value());
    REQUIRE(c.sync.sync().has_value());
    CHECK(c.cache.count().value() == 1);
    const auto installed = c.cache.all(true).value();
    REQUIRE(installed.size() == 1);
    CHECK(installed.front().id == key);
    CHECK(c.cache.release_titles().value() == std::map<std::string, std::string>{{key, "Sand II"}});
    CHECK(c.cache.releases_of(key).value() == std::vector<api::GameRelease>{{old, key, "Sand II"}});
    const auto rpg = app::load_collections(c.db).value();
    REQUIRE(rpg.size() == 1);
    CHECK(rpg.front().game == key);
    REQUIRE_OK(app::set_collection(c.db, {"RPG", key, false}));
    CHECK(app::load_collections(c.db).value().empty());

    // Rozdzielenie przychodzi jako dopisanie gry: stare powiązanie znika od razu.
    api::LibraryDeltaEvent split;
    split.from_rev = c.cache.rev().value().value();
    REQUIRE(lib.db.execute("UPDATE games SET main_id = NULL").has_value());
    REQUIRE(lib.store.log_game(other, false).has_value());
    split.rev = lib.rev();
    split.upserts = {{.id = old, .title = "Sand II", .sort_title = "Sand II"}};
    CHECK(c.sync.on_delta(split).value() == lib.rev());
    CHECK(c.cache.release_titles().value().empty());
    CHECK(c.cache.all(true).value().front().id == old);
}
