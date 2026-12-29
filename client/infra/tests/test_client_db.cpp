// Baza klienta (docs/db/client-schema.md): schemat 0001, „ESC1” odróżnia ją od bazy serwera, kopia
// biblioteki.
#include "es/cli/infra/client_db.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>

using namespace es::cli::infra;
namespace api = es::api;
namespace fs = std::filesystem;

namespace {

struct Dir {
    fs::path path = fs::temp_directory_path() / ("es_cli_db_test_" + std::to_string(std::random_device{}()));
    Dir() { fs::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

api::LibraryItem game(std::int64_t pid, std::string title, std::int64_t rev) {
    api::LibraryItem g;
    g.id = "gog:" + std::to_string(pid);
    g.title = title;
    g.sort_title = title;
    g.rev = rev;
    g.flags = {api::GameFlag::has_dlc};
    g.cover_sha256 = std::string(64, 'a');
    return g;
}

}  // namespace

TEST_CASE("Baza klienta: schemat 0001, ponowne otwarcie, obcy plik odrzucony", "[fast][client]") {
    const Dir dir;
    {
        auto db = open_client_db(dir.path / "client.sqlite");
        REQUIRE(db.has_value());
    }
    REQUIRE(open_client_db(dir.path / "client.sqlite").has_value());
    // Baza z innym application_id (np. serwera) nie jest migrowana jako baza klienta.
    {
        auto other = es::db::Database::open(dir.path / "inna.sqlite").value();
        REQUIRE(other.execute("PRAGMA application_id = 1163087409").has_value());
        REQUIRE(other.execute("PRAGMA user_version = 1").has_value());
    }
    const auto foreign = open_client_db(dir.path / "inna.sqlite");
    REQUIRE_FALSE(foreign.has_value());
    CHECK(foreign.error().code == es::db::DbErrc::foreign_database);
}

// 5c-29: baza ze schematem 1 (numery gier serwera) → tabele gier od nowa z kluczem tekstowym, pełna migawka;
// zainstalowane pakiety zostają.
TEST_CASE("Baza klienta: migracja 2 przechodzi na klucze gier i zostawia instalacje", "[fast][client]") {
    const Dir dir;
    {
        auto old = es::db::open_and_migrate(dir.path / "client.sqlite", client_migrations().first(1),
                                            kClientApplicationId)
                       .value();
        REQUIRE(old.execute("INSERT INTO library(game_id, source, title, sort_title, rev) "
                            "VALUES(6, 'gog', 'Stara', 'Stara', 1)")
                    .has_value());
        REQUIRE(old.execute("INSERT INTO meta(key, value) VALUES('library_rev', '40')").has_value());
        REQUIRE(old.execute("INSERT INTO images(game_id, kind) VALUES(6, 'logo')").has_value());
        REQUIRE(old.execute("INSERT INTO packages_installed(package_id, kind) VALUES('gog:7', 'gog_game')")
                    .has_value());
    }
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    CHECK(cache.count().value() == 0);
    CHECK_FALSE(cache.rev().value().has_value());
    CHECK(db.query_text("SELECT count(*) FROM images").value().value() == "0");
    CHECK(db.query_text("SELECT package_id FROM packages_installed").value().value() == "gog:7");
    REQUIRE(cache.apply({50, 50, false, {game(1207666943, "Nowa", 50)}, {}, std::nullopt}, true).has_value());
    CHECK(cache.find("gog:1207666943").value()->title == "Nowa");
}

// Nowa rejestracja (inny serwer): `since` starego serwera mieściło się w dzienniku nowego i stare gry
// zostawały.
TEST_CASE("Baza klienta: forget czysci biblioteke i rev poprzedniego serwera", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    REQUIRE(cache.apply({40, 40, false, {game(1, "Stara", 40)}, {}, std::nullopt}, true).has_value());
    REQUIRE(cache.rev().value() == 40);
    REQUIRE(db.execute("INSERT INTO images(game_id, kind, sha256) VALUES('gog:6', 'logo', zeroblob(32))")
                .has_value());
    REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
                       "VALUES('gog:6', 'logo', 0, 0, 'iidb', 'x', 0)")
                .has_value());
    // Kolekcje poprzedniego konta, także niewysłane, nie mogą trafić na nowe.
    REQUIRE(db.execute("INSERT INTO collections(name, game, member, pending) VALUES('RPG', 'gog:6', 1, 1)")
                .has_value());
    REQUIRE(db.execute("INSERT INTO meta(key, value) VALUES('collections_rev', '7')").has_value());
    REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('account.languages', 'de')").has_value());
    REQUIRE(db.execute("INSERT INTO packages_installed(package_id,state) VALUES('rom:8','installed')")
                .has_value());
    REQUIRE(db.execute("INSERT INTO runtime_bindings(game_id, rom_pkg) VALUES('emu:8','rom:8')").has_value());
    REQUIRE(db.execute("INSERT INTO save_locations(game_id,variant_id,emu_family,core) "
                       "VALUES('emu:8',8,'retroarch','snes')")
                .has_value());
    REQUIRE(cache.server("original").has_value());
    REQUIRE(cache.forget().has_value());
    CHECK(db.query_text("SELECT count(*) FROM local_bindings").value() == "1");
    CHECK(db.query_text("SELECT count(*) FROM save_locations").value() == "1");
    REQUIRE(cache.server("other").has_value());
    CHECK(db.query_text("SELECT count(*) FROM local_bindings").value() == "0");
    REQUIRE(cache.server("original").has_value());
    CHECK(db.query_text("SELECT count(*) FROM local_bindings").value() == "1");
    CHECK(db.query_text("SELECT count(*) FROM meta WHERE key = 'collections_rev'").value() == "0");
    CHECK(db.query_text("SELECT count(*) FROM settings WHERE key = 'account.languages'").value() == "0");
    CHECK_FALSE(cache.rev().value().has_value());
    CHECK(cache.count().value() == 0);
    // Grafiki i wybory poprzedniego serwera znikają; nowy serwer przysyła własne.
    for (const es::db::Sql sql :
         {es::db::Sql("SELECT COUNT(*) FROM images"), es::db::Sql("SELECT COUNT(*) FROM art_choice"),
          es::db::Sql("SELECT COUNT(*) FROM collections")}) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().value());
        CHECK(s->column_int(0) == 0);
    }
}

TEST_CASE("8-43: pochodzenie gry bierze sie z serwera, ktory zaczal pobieranie", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    const auto origin = [&](const std::string& pkg) {
        auto s = db.prepare("SELECT server_id FROM rom_origins WHERE rom_pkg = ?1");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, pkg).has_value());
        return s->step().value() ? s->column_text(0) : std::string{};
    };
    REQUIRE(db.execute("INSERT INTO packages_installed(package_id, state, rel_dir) VALUES"
                       "('rom:7', 'installing', 'roms/a'), ('rom:8', 'installed', 'roms/b')")
                .has_value());
    REQUIRE(db.execute("INSERT INTO runtime_intent VALUES"
                       "('dawny', 'emu:7', 7, 'rom:7', 'emu:x', NULL, '[]', '{}', 1, 'roms/a'),"
                       "('pierwszy', 'emu:7', 7, 'rom:7', 'emu:x', NULL, '[]', '{}', 2, 'roms/a')")
                .has_value());
    // Gracze z różnych serwerów: starsza instalacja zostaje bez pochodzenia, zamiast dostać cudze.
    REQUIRE(cache.server("drugi", true).has_value());
    CHECK(origin("rom:7") == "pierwszy");
    CHECK(origin("rom:8").empty());
    REQUIRE(cache.server("drugi").has_value());
    CHECK(origin("rom:7") == "pierwszy");
    CHECK(origin("rom:8") == "drugi");
}

TEST_CASE("7-25: zapomniane wyniki szukania tylko dla tytulow z dwiema nazwami", "[fast][client]") {
    const Dir dir;
    {
        auto old = es::db::open_and_migrate(dir.path / "client.sqlite", client_migrations().first(6),
                                            kClientApplicationId)
                       .value();
        REQUIRE(old.execute("INSERT INTO library(game_id, source, title, sort_title, rev) VALUES"
                            "('gog:1', 'gog', 'A / B', 'a / b', 1), ('gog:2', 'gog', 'AC/DC', 'ac/dc', 2), "
                            "('gog:3', 'gog', 'C / D', 'c / d', 3)")
                    .has_value());
        REQUIRE(old.execute("INSERT INTO series_search VALUES('gog:1', 9), ('gog:2', 9), ('gog:3', NULL)")
                    .has_value());
        REQUIRE(old.execute("INSERT INTO art_search VALUES('gog:1', 'igdb', NULL, 'A / B', 9), "
                            "('gog:2', 'igdb', NULL, 'AC/DC', 9), ('gog:3', 'igdb', '5', 'C / D', 9)")
                    .has_value());
    }
    auto db = es::db::open_and_migrate(dir.path / "client.sqlite", client_migrations().first(9),
                                       kClientApplicationId)
                  .value();
    CHECK(db.query_text("SELECT group_concat(game) FROM series_search").value() == "gog:2,gog:3");
    CHECK(db.query_text("SELECT group_concat(target) FROM art_search").value() == "gog:2,gog:3");
}

TEST_CASE("8-26: gry nieznalezione sa szukane od nowa, znane bez serii nie", "[fast][client]") {
    const Dir dir;
    {
        auto old = es::db::open_and_migrate(dir.path / "client.sqlite", client_migrations().first(15),
                                            kClientApplicationId)
                       .value();
        REQUIRE(old.execute("INSERT INTO series_search VALUES('a', 9), ('b', 9), ('c', NULL), ('d', 9)")
                    .has_value());
        REQUIRE(old.execute("INSERT INTO series(target, manual, series, grps, released) VALUES"
                            "('a', 0, '[]', '[]', 0), ('b', 0, '[]', '[]', 5)")
                    .has_value());
    }
    auto db = open_client_db(dir.path / "client.sqlite").value();
    CHECK(db.query_text("SELECT group_concat(game) FROM series_search").value() == "b,c");
}

TEST_CASE("7-32: gry bez trafienia i gry GOG sa pytane od nowa", "[fast][client]") {
    const Dir dir;
    {
        auto old = es::db::open_and_migrate(dir.path / "client.sqlite", client_migrations().first(9),
                                            kClientApplicationId)
                       .value();
        REQUIRE(old.execute("INSERT INTO art_search VALUES('gog:1', 'igdb', '5', 'A', 9), "
                            "('emu:nes:1', 'igdb', NULL, 'B', 9), ('emu:nes:2', 'igdb', '6', 'C', 9)")
                    .has_value());
    }
    auto db = open_client_db(dir.path / "client.sqlite").value();
    CHECK(db.query_text("SELECT group_concat(target) FROM art_search").value() == "emu:nes:2");
}

TEST_CASE("Baza klienta: strony biblioteki, rev dopiero po ostatniej stronie, usuniecia i czyszczenie",
          "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    CHECK_FALSE(cache.rev().value().has_value());

    api::LibraryPage first{10, 10, false, {game(1, "Alfa", 3), game(2, "Beta", 4)}, {}, std::string("c1")};
    REQUIRE(cache.apply(first, true).has_value());
    CHECK_FALSE(cache.rev().value().has_value());  // migawka niedokończona
    api::LibraryPage last{10, 10, false, {game(3, "Gamma", 5)}, {}, std::nullopt};
    REQUIRE(cache.apply(last, false).has_value());
    CHECK(cache.rev().value() == 10);
    CHECK(cache.count().value() == 3);
    const auto list = cache.all().value();
    REQUIRE(list.size() == 3);
    CHECK(list[0].title == "Alfa");
    CHECK(list[2].title == "Gamma");

    api::LibraryItem rich = game(4, "Delta", 6);
    rich.flags = {api::GameFlag::multi_disc, api::GameFlag::demo};
    rich.genres = {"Action", "Role-Playing"};
    rich.players = 4;
    rich.cover_sha256.reset();  // lista z bazy nie niesie okładki: dokłada ją `ClientCore`
    REQUIRE(cache.apply(api::LibraryPage{11, 11, false, {rich}, {"gog:4"}, std::nullopt}, false).has_value());
    REQUIRE(cache.apply(api::LibraryPage{11, 11, false, {rich}, {}, std::nullopt}, false).has_value());
    CHECK(cache.find("gog:4").value() == rich);
    REQUIRE(cache.apply(api::LibraryPage{11, 11, false, {}, {"gog:4"}, std::nullopt}, false).has_value());

    api::LibraryPage delta{12, 12, false, {game(2, "Beta 2", 12)}, {"gog:1"}, std::nullopt};
    REQUIRE(cache.apply(delta, false).has_value());
    CHECK(cache.rev().value() == 12);
    CHECK(cache.count().value() == 2);
    CHECK(cache.find("gog:2").value()->title == "Beta 2");
    CHECK_FALSE(cache.find("gog:1").value().has_value());

    // Przerwana migawka: po pierwszej stronie nie ma już starego rev.
    api::LibraryPage fresh{20, 20, false, {game(9, "Nowa", 20)}, {}, std::string("c2")};
    REQUIRE(cache.apply(fresh, true).has_value());
    CHECK(cache.count().value() == 1);
    CHECK_FALSE(cache.rev().value().has_value());
}

TEST_CASE("Baza klienta: gry Steam przezywaja migawke serwera i sa zawsze zainstalowane", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    auto steam = game(1, "Ze Steama", 1);
    steam.id = "steam:620";
    steam.source = es::api::GameSource::steam;
    CHECK(cache.set_steam({steam}).value());
    CHECK_FALSE(cache.set_steam({steam}).value());
    REQUIRE(cache.apply({40, 40, false, {game(1, "Z serwera", 40)}, {}, std::nullopt}, true).has_value());
    CHECK(cache.count().value() == 2);
    CHECK(cache.all(true).value().size() == 1);
    REQUIRE(db.execute("INSERT INTO packages_installed(package_id, state) VALUES('gog:1', 'installed')")
                .has_value());
    REQUIRE(db.execute("INSERT INTO images(game_id, kind, sha256) VALUES('gog:1', 'cover', zeroblob(32))")
                .has_value());
    REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('offline_game:gog:1', '{}'), "
                       "('offline_game:gog:7', '{}')")
                .has_value());
    REQUIRE(cache.forget().has_value());
    // Zainstalowana gra działa dalej, zanim nowy serwer przyśle swoją bibliotekę.
    CHECK(cache.find("gog:1").value()->title == "Z serwera");
    CHECK(db.query_text("SELECT count(*) FROM images").value() == "1");
    CHECK(db.query_text("SELECT group_concat(key) FROM settings WHERE key LIKE 'offline_game:%'").value() ==
          "offline_game:gog:1");
    REQUIRE(db.execute("DELETE FROM library WHERE game_id = 'gog:1'").has_value());
    CHECK(cache.find("steam:620").value()->title == "Ze Steama");
    CHECK(cache.set_steam({}).value());
    CHECK(cache.count().value() == 0);
}

TEST_CASE("8-32: dane filtrow w bazie klienta i czas gry", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    es::api::LibraryItem g;
    g.id = "gog:1";
    g.title = g.sort_title = "a";
    g.developer = "Konami";
    g.regions = {"USA", "Japan"};
    g.size = 5'000'000'000;
    es::api::LibraryPage page;
    page.upserts = {g};
    REQUIRE(cache.apply(page, true).has_value());
    CHECK(cache.find("gog:1").value() == g);

    PlayLog log(db);
    REQUIRE(log.add("gog:1", 100, 150).has_value());
    REQUIRE(log.add("gog:1", 200, 210).has_value());
    REQUIRE(log.add("gog:2", 300, 290).has_value());  // cofnięty zegar
    const auto played = log.played().value();
    CHECK(played.at("gog:1") == Played{210, 60});
    CHECK(played.at("gog:2") == Played{290, 0});
}

TEST_CASE("8-104: przerwana migawka nie zabiera zainstalowanych gier", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    REQUIRE(cache
                .apply({5,
                        5,
                        false,
                        {game(1, "Jest", 5), game(2, "Zniknie", 5), game(3, "Brak", 5)},
                        {},
                        std::nullopt},
                       true)
                .has_value());
    REQUIRE(db.execute("INSERT INTO packages_installed(package_id, state) "
                       "SELECT game_id, 'installed' FROM library WHERE title <> 'Brak'")
                .has_value());
    // Pierwsza strona nowej migawki i koniec połączenia.
    REQUIRE(cache.apply({9, 9, false, {game(4, "Nowa", 9)}, {}, std::string("dalej")}, true).has_value());
    CHECK(cache.all(true).value().size() == 2);
    CHECK_FALSE(cache.rev().value().has_value());
    // Pełna migawka: gra, której serwer już nie ma, znika.
    REQUIRE(cache.apply({9, 9, false, {game(4, "Nowa", 9)}, {}, std::string("dalej")}, true).has_value());
    REQUIRE(cache.apply({9, 9, false, {game(1, "Jest", 9)}, {}, std::nullopt}, false).has_value());
    CHECK(cache.all().value().size() == 2);
    CHECK(cache.all(true).value().size() == 1);
}
