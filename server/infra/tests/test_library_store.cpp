// Repozytorium biblioteki: `games` + `change_log` z jednym wierszem dziennika na grę (C-8).
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::infra;
using es::srv::domain::Game;
namespace api = es::api;

namespace {

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

Game game(std::string title) {
    Game g;
    g.source = api::GameSource::gog;
    g.sort_title = title;
    g.title = std::move(title);
    return g;
}

std::int64_t log_rows(Database& db) {
    auto s = db.prepare("SELECT COUNT(*) FROM change_log");
    REQUIRE(s.has_value());
    REQUIRE(s->step().value());
    return s->column_int(0);
}

}  // namespace

TEST_CASE("LibraryStore: zapis nadaje rev, ponowny zapis zostawia jeden wiersz dziennika",
          "[fast][library]") {
    Database db = migrated();
    LibraryStore store(db);
    CHECK(store.server_rev().value() == 0);
    CHECK(store.min_rev().value() == 0);

    const Game a = store.save_game(game("Alfa")).value();
    const Game b = store.save_game(game("Beta")).value();
    CHECK(a.id != b.id);
    CHECK(b.rev > a.rev);
    CHECK(store.server_rev().value() == b.rev);

    Game a2 = a;
    a2.title = "Alfa 2";
    a2.flags = 1;
    const Game saved = store.save_game(a2).value();
    CHECK(saved.rev > b.rev);
    CHECK(log_rows(db) == 2);
    CHECK(store.find_game(a.id).value().value() == saved);

    const auto changes = store.changes_since(a.rev, 10).value();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].id == b.id);
    CHECK(changes[1].id == a.id);
    CHECK(changes[1].game->title == "Alfa 2");
}

TEST_CASE("LibraryStore: tombstone, migawka bez usunietych, przywrocenie", "[fast][library]") {
    Database db = migrated();
    LibraryStore store(db);
    const Game a = store.save_game(game("A")).value();
    const Game b = store.save_game(game("B")).value();
    const Game c = store.save_game(game("C")).value();

    CHECK(store.delete_game(b.id).value());
    CHECK_FALSE(store.delete_game(b.id).value());
    CHECK_FALSE(store.delete_game(999).value());

    const auto snap = store.snapshot(0, 10).value();
    REQUIRE(snap.size() == 2);
    CHECK(snap[0].id == a.id);
    CHECK(snap[1].id == c.id);
    CHECK(store.snapshot(a.id, 1).value().front().id == c.id);

    const auto changes = store.changes_since(c.rev, 10).value();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].id == b.id);
    CHECK_FALSE(changes[0].game.has_value());

    Game back = store.find_game(b.id).value().value();
    CHECK(back.deleted);
    back = store.save_game(back).value();
    CHECK_FALSE(back.deleted);
    CHECK(store.snapshot(0, 10).value().size() == 3);
}

TEST_CASE("LibraryStore: niepoprawne dane i nieznane id odrzucone bez wpisu w dzienniku", "[fast][library]") {
    Database db = migrated();
    LibraryStore store(db);
    CHECK(store.save_game(game("")).error().code == DbErrc::constraint);
    Game old = game("Stara");
    old.year = 1900;
    CHECK(store.save_game(old).error().code == DbErrc::constraint);
    Game ghost = game("Duch");
    ghost.id = 77;
    CHECK(store.save_game(ghost).error().code == DbErrc::constraint);
    Game unknown_system = game("X");
    unknown_system.system_id = "nie_ma";
    CHECK(store.save_game(unknown_system).error().code == DbErrc::constraint);
    CHECK(log_rows(db) == 0);
    CHECK(store.snapshot(0, 10).value().empty());

    REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('library.min_rev', '17')").has_value());
    CHECK(store.min_rev().value() == 17);
}

TEST_CASE("8-32: producent, regiony i rozmiar z wydaniami; zmiana trafia do gry z listy", "[fast][library]") {
    Database db = migrated();
    LibraryStore store(db);
    const Game a = store.save_game(game("A")).value();
    const Game b = store.save_game(game("B")).value();
    REQUIRE(db.execute("INSERT INTO systems(id, name) VALUES('t', 'T')").has_value());
    REQUIRE(
        db.execute("INSERT INTO game_meta(game_id, developer) SELECT id, 'Konami' FROM games").has_value());
    REQUIRE(
        db.execute("INSERT INTO rom_variants(game_id, system_id, regions_json, size) "
                   "SELECT id, 't', CASE title WHEN 'A' THEN '[\"USA\"]' ELSE '[\"USA\",\"Europe\"]' END, "
                   "CASE title WHEN 'A' THEN 5 ELSE 9 END FROM games")
            .has_value());
    REQUIRE(
        db.execute("UPDATE games SET main_id = (SELECT id FROM games WHERE title = 'A') WHERE title = 'B'")
            .has_value());
    const auto snap = store.snapshot(0, 10).value();
    REQUIRE(snap.size() == 1);
    CHECK(snap[0].developer == "Konami");
    CHECK(snap[0].regions.size() == 2);
    CHECK(snap[0].size == 9);

    const auto rev = store.find_game(b.id).value()->rev;
    REQUIRE(store.touch_game(b.id).has_value());
    const auto changes = store.changes_since(rev, 10).value();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].id == a.id);
    CHECK(changes[0].game.has_value());

    // Znaki, których klient nie przyjmuje, i uszkodzona lista regionów nie zatrzymują strony biblioteki.
    REQUIRE(
        db.execute("UPDATE game_meta SET developer = char(8206) || 'Kon' || char(10) || 'ami' || char(173), "
                   "genres_json = '[\"Akcja\\u200e\",\"Akcja\",\"\\u200b\"]'")
            .has_value());
    REQUIRE(db.execute("UPDATE games SET title = char(65279) WHERE title = 'A'").has_value());
    REQUIRE(db.execute("UPDATE rom_variants SET regions_json = 'zly'").has_value());
    const auto cleaned = store.snapshot(0, 10).value().front();
    CHECK(cleaned.developer == "Konami");
    CHECK(cleaned.genres == std::vector<std::string>{"Akcja"});
    CHECK(cleaned.title == "?");
    CHECK(cleaned.regions.empty());
}
