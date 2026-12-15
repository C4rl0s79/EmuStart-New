// `GET /library` w warstwie przypadków użycia: migawka przez wiele stron, delty, reset (events.md §4.2–4.3).
#include "es/srv/app/library.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <set>

using namespace es::srv;
namespace api = es::api;

namespace {

struct Lib {
    infra::Database db;
    infra::LibraryStore store;
    app::LibraryService service;

    static infra::Database migrated() {
        auto db = infra::Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(infra::migrate(*db, infra::server_migrations()).has_value());
        return std::move(*db);
    }
    Lib() : db(migrated()), store(db), service(store) {}

    domain::Game add(const std::string& title) {
        domain::Game g;
        g.title = title;
        g.sort_title = title;
        return store.save_game(g, std::to_string(next_pid++)).value();
    }
    int next_pid = 100;
    api::LibraryPage page(api::LibraryQuery q) { return service.page(q).value(); }
};

// Klient: stosuje strony do lokalnej kopii i zwraca końcowe `library_rev`.
std::int64_t apply_all(Lib& lib, api::LibraryQuery q, std::map<std::string, std::string>& local) {
    std::int64_t rev = 0;
    for (;;) {
        const api::LibraryPage p = lib.page(q);
        REQUIRE_FALSE(p.reset);
        for (const auto& it : p.upserts) {
            local[it.id] = it.title;
        }
        for (const auto& id : p.deletes) {
            local.erase(id);
        }
        rev = p.rev;
        if (!p.next_cursor) {
            return rev;
        }
        q = api::LibraryQuery{std::nullopt, p.next_cursor, q.limit};
    }
}

}  // namespace

TEST_CASE("Biblioteka: migawka po stronach z rownolegla zmiana, potem since oddaje zmiane",
          "[fast][library]") {
    Lib lib;
    std::vector<domain::Game> games;
    for (int i = 0; i < 7; ++i) {
        games.push_back(lib.add("Gra " + std::to_string(i)));
    }
    const std::int64_t start_rev = lib.store.server_rev().value();

    api::LibraryPage first = lib.page(api::LibraryQuery{std::nullopt, std::nullopt, 3});
    CHECK(first.rev == start_rev);
    CHECK(first.upserts.size() == 3);
    REQUIRE(first.next_cursor.has_value());

    // Zmiana w trakcie stronicowania: gra z pierwszej strony i usunięcie gry z dalszej.
    domain::Game changed = games[0];
    changed.title = "Gra 0 nowa";
    REQUIRE(lib.store.save_game(changed).has_value());
    REQUIRE(lib.store.delete_game(games[5].id).value());

    std::map<std::string, std::string> local;
    for (const auto& it : first.upserts) {
        local[it.id] = it.title;
    }
    const std::int64_t snap_rev =
        apply_all(lib, api::LibraryQuery{std::nullopt, first.next_cursor, 3}, local);
    CHECK(snap_rev == start_rev);  // rev migawki z chwili pierwszej strony

    const std::int64_t final_rev = apply_all(lib, api::LibraryQuery{snap_rev, std::nullopt, 3}, local);
    CHECK(final_rev == lib.store.server_rev().value());
    CHECK(local.size() == 6);
    CHECK(local.at(games[0].key) == "Gra 0 nowa");
    CHECK_FALSE(local.contains(games[5].key));
}

TEST_CASE("Biblioteka: delta po stronach, pusta delta, reset dla since spoza dziennika", "[fast][library]") {
    Lib lib;
    for (int i = 0; i < 5; ++i) {
        lib.add("G" + std::to_string(i));
    }
    const std::int64_t server_rev = lib.store.server_rev().value();

    const api::LibraryPage d1 = lib.page(api::LibraryQuery{0, std::nullopt, 2});
    CHECK(d1.upserts.size() == 2);
    CHECK(d1.rev == d1.upserts.back().rev);
    CHECK(d1.next_cursor == "d" + std::to_string(d1.rev));

    const api::LibraryPage empty = lib.page(api::LibraryQuery{server_rev, std::nullopt, 10});
    CHECK(empty.rev == server_rev);
    CHECK(empty.upserts.empty());
    CHECK_FALSE(empty.next_cursor.has_value());

    const api::LibraryPage future = lib.page(api::LibraryQuery{server_rev + 1, std::nullopt, 10});
    CHECK(future.reset);
    CHECK(future.rev == server_rev);

    REQUIRE(lib.db.execute("INSERT INTO settings(key, value) VALUES('library.min_rev', '3')").has_value());
    CHECK(lib.page(api::LibraryQuery{2, std::nullopt, 10}).reset);
    CHECK_FALSE(lib.page(api::LibraryQuery{3, std::nullopt, 10}).reset);

    CHECK(lib.page(api::LibraryQuery{std::nullopt, "s999-1", 10}).reset);
}

TEST_CASE("Biblioteka: kursor, ktorego serwer nie wydal, to 422", "[fast][library]") {
    Lib lib;
    for (const char* bad : {"x1", "s1", "d01"}) {
        const auto r = lib.service.page(api::LibraryQuery{std::nullopt, std::string(bad), 10});
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == api::ErrorCode::validation_failed);
        CHECK(r.error().pointer == "/cursor");
    }
}

// 5c-29 (zgłoszenie 2026-12-15: logo innej gry po zmianie serwera): ta sama gra na dwóch serwerach ma ten sam
// klucz, choć numery wewnętrzne się różnią; gra bez numeru platformy nie wychodzi do klientów.
TEST_CASE("Biblioteka: ten sam klucz gry na dwoch serwerach, numer wewnetrzny nie wychodzi",
          "[fast][library]") {
    Lib first;
    Lib second;
    domain::Game g;
    g.title = "Agarest";
    g.sort_title = "agarest";
    REQUIRE(first.store.save_game(g, "1207666943").has_value());
    domain::Game other = g;
    other.title = "Neverwinter";
    REQUIRE(second.store.save_game(other, "1207658787").has_value());  // inna kolejność: inne numery
    const auto on_second = second.store.save_game(g, "1207666943").value();
    domain::Game no_key = g;
    no_key.title = "Bez numeru";
    REQUIRE(second.store.save_game(no_key).has_value());
    CHECK(on_second.id != first.store.find_game(1).value()->id);

    const auto keys = [](Lib& lib) {
        std::map<std::string, std::string> out;
        for (const auto& it : lib.page(api::LibraryQuery{}).upserts) {
            out[it.id] = it.title;
        }
        return out;
    };
    CHECK(keys(first) == std::map<std::string, std::string>{{"gog:1207666943", "Agarest"}});
    CHECK(keys(second) == std::map<std::string, std::string>{{"gog:1207658787", "Neverwinter"},
                                                             {"gog:1207666943", "Agarest"}});
    const auto delta = second.page(api::LibraryQuery{0, std::nullopt, 100});
    CHECK(delta.upserts.size() == 2);  // gra bez numeru pominięta także w delcie
}
