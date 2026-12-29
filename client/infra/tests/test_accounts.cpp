// 6d-1: kilku graczy w jednej bazie; dane gracza wędrują między bazą programu a jego plikiem.
#include "es/cli/infra/accounts.hpp"
#include "es/cli/infra/client_db.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>

using namespace es::cli::infra;
using es::db::Database;
using es::db::Sql;

namespace {

struct TempDir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_accounts_" + std::to_string(std::random_device{}()));
    TempDir() { std::filesystem::create_directories(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::string text(Database& db, Sql sql) {
    return db.query_text(sql).value().value_or("-");
}

}  // namespace

TEST_CASE("Grafiki: kopia metadanych po utracie bazy, zgodność konta i poprzednia generacja",
          "[fast][client][media]") {
    const TempDir dir;
    {
        auto db = open_client_db(dir.path / "client.sqlite").value();
        REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
                           "VALUES('gog:1','cover',0,1,'steamgriddb','pierwszy',1)")
                    .has_value());
        REQUIRE(db.execute("INSERT INTO art_image VALUES('steamgriddb','pierwszy','abc',0)").has_value());
        REQUIRE(db.execute("INSERT INTO settings VALUES('private','secret')").has_value());
        REQUIRE(backup_art(db, dir.path, "A", "1").has_value());
        REQUIRE(db.execute("UPDATE art_choice SET ref='drugi'").has_value());
        REQUIRE(backup_art(db, dir.path, "A", "1").has_value());
    }
    {
        auto copy = Database::open_read_only(dir.path / "art-index.sqlite").value();
        CHECK(text(copy, "SELECT count(*) FROM sqlite_master WHERE name='settings'") == "0");
    }
    auto restored = open_client_db(dir.path / "empty.sqlite").value();
    CHECK_FALSE(restore_art(restored, dir.path, "B", "1").has_value());
    CHECK_FALSE(restore_art(restored, dir.path, "A", "2").has_value());
    CHECK(text(restored, "SELECT count(*) FROM art_choice") == "0");
    REQUIRE(restore_art(restored, dir.path, "A", "1").has_value());
    CHECK(text(restored, "SELECT ref || pending FROM art_choice") == "drugi1");
    CHECK(text(restored, "SELECT sha256 FROM art_image") == "abc");
    REQUIRE(restored.execute("DELETE FROM art_choice").has_value());
    REQUIRE(restore_art(restored, dir.path, "A", "1").has_value());
    CHECK(text(restored, "SELECT count(*) FROM art_choice") == "0");
    std::ofstream(dir.path / "art-index.sqlite", std::ios::trunc) << "uszkodzona";
    auto fallback = open_client_db(dir.path / "fallback.sqlite").value();
    REQUIRE(restore_art(fallback, dir.path, "A", "1").has_value());
    CHECK(text(fallback, "SELECT ref FROM art_choice") == "pierwszy");
}

TEST_CASE("8-119: kopia wyborow gracza przed pobraniem calosci", "[fast][client]") {
    const TempDir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    const auto folder = dir.path / "kopie";
    REQUIRE(db.execute("INSERT INTO collections(name, game, member) VALUES('RPG', 'gog:1', 1)").has_value());
    CHECK_FALSE(copy_choices(db, folder).value().has_value());  // serwer niczego jeszcze nie potwierdził
    for (const Sql sql :
         {Sql("INSERT INTO meta(key, value) VALUES('collections_rev', '7')"),
          Sql("INSERT INTO series(target, manual, series, grps, released) VALUES('gog:1', 1, '[\"Moja\"]', "
              "'[]', 0), ('gog:2', 0, '[\"Automat\"]', '[]', 0)"),
          Sql("INSERT INTO art_choice(target, kind, animated, manual, provider, ref) "
              "VALUES('gog:1', 'cover', 0, 1, 'steamgriddb', 'x')"),
          Sql("INSERT INTO settings(key, value) VALUES('library.hidden', 'PS1'), ('private', 'secret')")}) {
        REQUIRE(db.execute(sql).has_value());
    }
    const auto file = copy_choices(db, folder).value();
    REQUIRE(file.has_value());
    CHECK(file->parent_path() == folder);
    auto copy = Database::open_read_only(*file).value();
    CHECK(text(copy, "SELECT name || game FROM collections") == "RPGgog:1");
    CHECK(text(copy, "SELECT group_concat(target) FROM series") == "gog:1");
    CHECK(text(copy, "SELECT ref FROM art_choice") == "x");
    CHECK(text(copy, "SELECT group_concat(key) FROM settings") == "library.hidden");

    std::ofstream(dir.path / "plik") << "x";  // folderu nie da się utworzyć
    CHECK_FALSE(copy_choices(db, dir.path / "plik" / "kopie").has_value());
}

TEST_CASE("6d-1: dane gracza sa osobne, gry i foldery wspolne", "[fast][client]") {
    const TempDir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    AccountStore store(db, dir.path);
    CHECK(store.list().value() == std::vector<Account>{{1, ""}});
    CHECK(store.active().value() == 1);
    CHECK(store.folder(1) == dir.path);
    REQUIRE(store.rename("ala").has_value());
    for (const Sql sql :
         {Sql("INSERT INTO settings(key, value) VALUES('look.animations', '0'), ('library.hidden', 'PS1'), "
              "('dir.games', 'D:/gry'), ('save_account', 'ala'), ('offline_game:gog:1', '{}'), "
              "('gogsaves.1', 'D:/z')"),
          Sql("INSERT INTO packages_installed(package_id, state) VALUES('gog:1', 'installed')"),
          Sql("INSERT INTO collections(name, game, member) VALUES('Ulubione', 'gog:1', 1)"),
          Sql("INSERT INTO meta(key, value) VALUES('art_rev', '7')"),
          Sql("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
              "VALUES('gog:1', 'cover', 0, 1, 'steamgriddb', 'x', 0)")}) {
        REQUIRE(db.execute(sql).has_value());
    }

    const auto second = store.create().value();
    CHECK(second == 2);
    CHECK(store.active().value() == 2);
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'look.animations'") == "0");
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'dir.games'") == "D:/gry");
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'offline_game:gog:1'") == "{}");
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'gogsaves.1'") == "D:/z");
    CHECK(text(db, "SELECT count(*) FROM settings WHERE key IN ('library.hidden', 'save_account')") == "0");
    CHECK(text(db, "SELECT count(*) FROM collections") == "0");
    CHECK(text(db, "SELECT count(*) FROM meta") == "0");
    CHECK(text(db, "SELECT count(*) FROM packages_installed") == "1");
    CHECK(text(db, "SELECT pending FROM art_choice") == "2");

    // Zmiana drugiego gracza nie rusza pierwszego i odwrotnie.
    REQUIRE(store.rename("ola").has_value());
    REQUIRE(db.execute("UPDATE settings SET value = '1' WHERE key = 'look.animations'").has_value());
    REQUIRE(db.execute("UPDATE art_choice SET ref = 'y'").has_value());
    REQUIRE(store.activate(1).has_value());
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'look.animations'") == "0");
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'library.hidden'") == "PS1");
    CHECK(text(db, "SELECT ref || pending FROM art_choice") == "x0");
    CHECK(text(db, "SELECT name FROM collections") == "Ulubione");
    REQUIRE(store.activate(2).has_value());
    CHECK(text(db, "SELECT ref || pending FROM art_choice") == "y2");
    CHECK(text(db, "SELECT value FROM settings WHERE key = 'look.animations'") == "1");
    CHECK(store.list().value() == std::vector<Account>{{1, "ala"}, {2, "ola"}});
    CHECK_FALSE(store.activate(9).has_value());
    CHECK(store.active().value() == 2);
}

TEST_CASE("6d-1: usuniecie gracza i niedokonczona rejestracja", "[fast][client]") {
    const TempDir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    AccountStore store(db, dir.path);
    CHECK_FALSE(store.remove(1).has_value());  // jedyny
    REQUIRE(store.prune().has_value());
    CHECK(store.list().value().size() == 1);
    std::ofstream(dir.path / "device.bin") << "x";
    REQUIRE(db.execute("INSERT INTO collections(name, game, member) VALUES('A', 'gog:1', 1)").has_value());

    REQUIRE(store.create().has_value());
    REQUIRE(store.prune().has_value());  // drugi nie dokończył rejestracji
    CHECK(store.list().value() == std::vector<Account>{{1, ""}});
    CHECK(store.active().value() == 1);
    CHECK(text(db, "SELECT count(*) FROM collections") == "1");
    CHECK_FALSE(std::filesystem::exists(store.folder(2)));

    REQUIRE(store.create().value() == 2);
    std::ofstream(store.folder(2) / "device.bin") << "y";
    REQUIRE(store.remove(1).has_value());
    CHECK(store.active().value() == 2);
    CHECK_FALSE(std::filesystem::exists(dir.path / "device.bin"));
    CHECK(std::filesystem::exists(dir.path / "client.sqlite"));
    CHECK(text(db, "SELECT count(*) FROM collections") == "0");
}

TEST_CASE("6d-1: usuniecie biezacego gracza czeka na nastepny start", "[fast][client]") {
    const TempDir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    AccountStore store(db, dir.path);
    std::ofstream(dir.path / "device.bin") << "x";
    REQUIRE(store.create().value() == 2);
    std::ofstream(store.folder(2) / "device.bin") << "y";
    REQUIRE(db.execute("INSERT INTO collections(name, game, member) VALUES('A', 'gog:1', 1)").has_value());

    REQUIRE(store.remove_later(2).has_value());
    CHECK(store.active().value() == 2);  // sesja dalej widzi swoje dane
    CHECK(text(db, "SELECT count(*) FROM collections") == "1");
    REQUIRE(store.prune().has_value());
    CHECK(store.active().value() == 1);
    CHECK(store.list().value().size() == 1);
    CHECK(text(db, "SELECT count(*) FROM collections") == "0");
    CHECK(text(db, "SELECT count(*) FROM settings WHERE key = 'accounts.remove'") == "0");

    REQUIRE(store.remove_later(1).has_value());  // jedyny zaczyna od nowa
    REQUIRE(store.prune().has_value());
    CHECK(store.list().value() == std::vector<Account>{{2, ""}});
    CHECK_FALSE(std::filesystem::exists(dir.path / "device.bin"));
    CHECK_FALSE(std::filesystem::exists(store.folder(2) / "device.bin"));
}

TEST_CASE("6d-1: nowy gracz nie dostaje folderu, ktorego nie dalo sie usunac", "[fast][client]") {
    const TempDir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    AccountStore store(db, dir.path);
    std::filesystem::create_directories(store.folder(2));
    std::ofstream held(store.folder(2) / "keys.bin");  // otwarty plik nie daje się usunąć
    held << "cudze" << std::flush;
    CHECK(store.create().value() == 3);
    CHECK(std::filesystem::exists(store.folder(2) / "keys.bin"));
}
