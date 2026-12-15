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

api::LibraryItem game(std::int64_t id, std::string title, std::int64_t rev) {
    api::LibraryItem g;
    g.id = id;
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

// Nowa rejestracja (inny serwer): `since` starego serwera mieściło się w dzienniku nowego i stare gry
// zostawały.
TEST_CASE("Baza klienta: forget czysci biblioteke i rev poprzedniego serwera", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    LibraryCache cache(db);
    REQUIRE(cache.apply({40, 40, false, {game(1, "Stara", 40)}, {}, std::nullopt}, true).has_value());
    REQUIRE(cache.rev().value() == 40);
    REQUIRE(
        db.execute("INSERT INTO images(game_id, kind, sha256) VALUES(6, 'logo', zeroblob(32))").has_value());
    REQUIRE(db.execute("INSERT INTO media_choice(game_id, kind) VALUES(6, 'logo')").has_value());
    REQUIRE(cache.forget().has_value());
    CHECK_FALSE(cache.rev().value().has_value());
    CHECK(cache.count().value() == 0);
    // 2026-12-15: grafika gry 6 starego serwera nie trafia do gry 6 nowego serwera (logo innej gry).
    for (const es::db::Sql sql :
         {es::db::Sql("SELECT COUNT(*) FROM images"), es::db::Sql("SELECT COUNT(*) FROM media_choice")}) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().value());
        CHECK(s->column_int(0) == 0);
    }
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

    api::LibraryPage delta{12, 12, false, {game(2, "Beta 2", 12)}, {1}, std::nullopt};
    REQUIRE(cache.apply(delta, false).has_value());
    CHECK(cache.rev().value() == 12);
    CHECK(cache.count().value() == 2);
    CHECK(cache.find(2).value()->title == "Beta 2");
    CHECK_FALSE(cache.find(1).value().has_value());

    // Przerwana migawka: po pierwszej stronie nie ma już starego rev.
    api::LibraryPage fresh{20, 20, false, {game(9, "Nowa", 20)}, {}, std::string("c2")};
    REQUIRE(cache.apply(fresh, true).has_value());
    CHECK(cache.count().value() == 1);
    CHECK_FALSE(cache.rev().value().has_value());
}
