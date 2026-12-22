#include "temp_dir.hpp"

#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>

using namespace es::srv::infra;

namespace {

std::string script_a() {
    return "CREATE TABLE a(id INTEGER PRIMARY KEY);";
}
std::string script_b() {
    return "CREATE TABLE b(id INTEGER PRIMARY KEY);";
}
// Pierwsza instrukcja się udaje, druga nie: cała migracja musi zostać wycofana.
std::string script_broken() {
    return "CREATE TABLE c(id INTEGER PRIMARY KEY); INSERT INTO nie_ma_takiej_tabeli VALUES(1);";
}

bool table_exists(Database& db, const std::string& name) {
    auto stmt = db.prepare("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?1");
    REQUIRE(stmt.has_value());
    REQUIRE(stmt->bind_text(1, name));
    REQUIRE(*stmt->step());
    return stmt->column_int(0) == 1;
}

// Cały zapis schematu: porównanie przed i po ponownym otwarciu.
std::string schema_dump(Database& db) {
    auto stmt = db.prepare("SELECT type, name, sql FROM sqlite_master ORDER BY type, name");
    REQUIRE(stmt.has_value());
    std::string out;
    while (*stmt->step()) {
        out += stmt->column_text(0) + "|" + stmt->column_text(1) + "|" + stmt->column_text(2) + "\n";
    }
    return out;
}

std::int64_t version_of(Database& db) {
    const auto v = db.user_version();
    REQUIRE(v.has_value());
    return *v;
}

}  // namespace

TEST_CASE("Migracje: pusta baza w pamieci dostaje najnowsza wersje i pelny schemat", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto version = migrate(*db, server_migrations());
    REQUIRE(version.has_value());
    CHECK(*version == latest_version(server_migrations()));
    CHECK(version_of(*db) == latest_version(server_migrations()));
    CHECK(table_exists(*db, "users"));
    CHECK(table_exists(*db, "change_log"));
    CHECK(table_exists(*db, "audit_log"));
}

TEST_CASE("Migracje: ponowne migrate na aktualnej bazie niczego nie zmienia", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    const std::string before = schema_dump(*db);
    const auto again = migrate(*db, server_migrations());
    REQUIRE(again.has_value());
    CHECK(*again == latest_version(server_migrations()));
    CHECK(schema_dump(*db) == before);
}

TEST_CASE("Migracje: plik - WAL, synchronous NORMAL, klucze obce, najnowsza wersja", "[fast][migrations]") {
    const testing::TempDir dir;
    auto db = open_and_migrate(dir.file("server.sqlite"));
    INFO((db ? std::string() : db.error().message));
    REQUIRE(db.has_value());
    CHECK(version_of(*db) == latest_version(server_migrations()));
    CHECK(db->query_text("PRAGMA journal_mode")->value_or("") == "wal");
    CHECK(db->query_text("PRAGMA synchronous")->value_or("") == "1");  // 1 = NORMAL
    CHECK(db->query_text("PRAGMA foreign_keys")->value_or("") == "1");
}

TEST_CASE("Migracje: ponowne otwarcie pliku nie zmienia schematu ani wersji", "[fast][migrations]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    std::string before;
    {
        auto db = open_and_migrate(file);
        REQUIRE(db.has_value());
        before = schema_dump(*db);
    }
    auto db = open_and_migrate(file);
    REQUIRE(db.has_value());
    CHECK(version_of(*db) == latest_version(server_migrations()));
    CHECK(schema_dump(*db) == before);
}

TEST_CASE("Migracje: baza nowsza niz kod jest odrzucona bez zmian w pliku", "[fast][migrations]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(db->execute("CREATE TABLE zachowaj(x INTEGER)").has_value());
        REQUIRE(db->execute("PRAGMA application_id = 1163087409").has_value());
        REQUIRE(db->execute("PRAGMA user_version = 99").has_value());
    }
    const std::string before = testing::read_file(file);
    REQUIRE_FALSE(before.empty());

    const auto opened = open_and_migrate(file);
    REQUIRE_FALSE(opened.has_value());
    CHECK(opened.error().code == DbErrc::schema_too_new);
    CHECK(opened.error().message.find("99") != std::string::npos);

    CHECK(testing::read_file(file) == before);  // plik bez ani jednego zmienionego bajtu
    CHECK_FALSE(std::filesystem::exists(dir.file("server.sqlite-wal")));
    CHECK_FALSE(std::filesystem::exists(dir.file("server.sqlite-journal")));
}

TEST_CASE("Migracje: migrate() na polaczeniu z nowsza wersja tez zwraca schema_too_new",
          "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(db->execute("PRAGMA application_id = 1163087409").has_value());
    REQUIRE(db->execute("PRAGMA user_version = 99").has_value());
    const auto r = migrate(*db, server_migrations());
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::schema_too_new);
    CHECK(version_of(*db) == 99);
}

TEST_CASE("Migracje: blad w migracji wycofuje cala migracje i zostawia poprzednia wersje",
          "[fast][migrations]") {
    const std::array<Migration, 3> migrations{{
        {1, "a", &script_a},
        {2, "zepsuta", &script_broken},
        {3, "b", &script_b},
    }};
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto r = migrate(*db, migrations);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::migration_failed);
    CHECK(r.error().message.find("migracja 2") != std::string::npos);
    CHECK(version_of(*db) == 1);  // migracja 1 zatwierdzona
    CHECK(table_exists(*db, "a"));
    CHECK_FALSE(table_exists(*db, "c"));  // CREATE TABLE z migracji 2 wycofany
    CHECK_FALSE(table_exists(*db, "b"));  // migracja 3 nie ruszyła
}

TEST_CASE("Migracje: nowa migracja dopisuje sie do istniejacej bazy (tylko do przodu)",
          "[fast][migrations]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    const std::array<Migration, 1> v1{{{1, "a", &script_a}}};
    const std::array<Migration, 2> v2{{{1, "a", &script_a}, {2, "b", &script_b}}};
    {
        auto db = open_and_migrate(file, v1);
        REQUIRE(db.has_value());
        CHECK(version_of(*db) == 1);
    }
    {
        auto db = open_and_migrate(file, v2);
        REQUIRE(db.has_value());
        CHECK(version_of(*db) == 2);
        CHECK(table_exists(*db, "a"));
        CHECK(table_exists(*db, "b"));
    }
    // Starszy kod na nowszej bazie: odmowa, nie cofanie.
    const auto old = open_and_migrate(file, v1);
    REQUIRE_FALSE(old.has_value());
    CHECK(old.error().code == DbErrc::schema_too_new);
}

TEST_CASE("Migracje: lista z dziura, duplikatem albo bez skryptu to bad_migrations", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const std::array<Migration, 2> gap{{{1, "a", &script_a}, {3, "b", &script_b}}};
    CHECK(migrate(*db, gap).error().code == DbErrc::bad_migrations);
    const std::array<Migration, 2> dup{{{1, "a", &script_a}, {1, "b", &script_b}}};
    CHECK(migrate(*db, dup).error().code == DbErrc::bad_migrations);
    const std::array<Migration, 1> from_two{{{2, "b", &script_b}}};
    CHECK(migrate(*db, from_two).error().code == DbErrc::bad_migrations);
    const std::array<Migration, 1> no_script{{{1, "a", nullptr}}};
    CHECK(migrate(*db, no_script).error().code == DbErrc::bad_migrations);
    CHECK(version_of(*db) == 0);
}

TEST_CASE("Migracje: pusta lista nic nie robi", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto r = migrate(*db, std::span<const Migration>{});
    REQUIRE(r.has_value());
    CHECK(*r == 0);
}

TEST_CASE("Migracje: plik nie bedacy baza SQLite to blad, nie nadpisanie", "[fast][migrations]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    {
        std::ofstream out(file, std::ios::binary);
        out << "to nie jest baza danych SQLite, tylko zwykly tekst o dlugosci wiekszej niz naglowek "
               "bazy.........";
    }
    const std::string before = testing::read_file(file);
    const auto r = open_and_migrate(file);
    REQUIRE_FALSE(r.has_value());
    CHECK(testing::read_file(file) == before);
}

TEST_CASE("Migracje: wersja pliku bez pliku to nullopt, z plikiem to user_version", "[fast][migrations]") {
    const testing::TempDir dir;
    const auto none = read_file_version(dir.file("brak.sqlite"));
    REQUIRE(none.has_value());
    CHECK_FALSE(none->has_value());
    REQUIRE(open_and_migrate(dir.file("ok.sqlite")).has_value());
    const auto some = read_file_version(dir.file("ok.sqlite"));
    REQUIRE(some.has_value());
    CHECK(some->value_or(-1) == latest_version(server_migrations()));
}

TEST_CASE("Migracje 0003: przebudowa chunks zachowuje wiersze, sfc_slice wymaga kontenera i offsetu",
          "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto all = server_migrations();
    REQUIRE(migrate(*db, all.first(2)).has_value());
    REQUIRE(db->execute("INSERT INTO chunks(sha256, size, csize, comp, loc_kind) "
                        "VALUES(zeroblob(32), 5, 5, 'none', 'store')")
                .has_value());
    REQUIRE(migrate(*db, all).has_value());
    auto n = db->prepare("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'store' AND size = 5");
    REQUIRE(n.has_value());
    REQUIRE(n->step().value());
    CHECK(n->column_int(0) == 1);
    // sfc_slice bez kontenera albo offsetu odrzucony; z kontenerem przyjęty.
    CHECK_FALSE(db->execute("INSERT INTO chunks(sha256, size, csize, comp, loc_kind) "
                            "VALUES(randomblob(32), 1, 1, 'none', 'sfc_slice')")
                    .has_value());
    REQUIRE(
        db->execute("INSERT INTO sfc_containers(sha256, size, chunks) VALUES(zeroblob(32), 10, zeroblob(32))")
            .has_value());
    CHECK(db->execute("INSERT INTO chunks(sha256, size, csize, comp, loc_kind, loc_sfc, loc_offset) "
                      "VALUES(randomblob(32), 1, 1, 'none', 'sfc_slice', zeroblob(32), 3)")
              .has_value());
}

TEST_CASE("Migracje 0014: aktualny build pobranej gry wraca do new, inne bez zmian", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto all = server_migrations();
    REQUIRE(migrate(*db, all.first(13)).has_value());
    REQUIRE(
        db->execute("INSERT INTO gog_products(product_id, current_build_id) VALUES('1', 'b2'), ('2', NULL)")
            .has_value());
    REQUIRE(db->execute("INSERT INTO gog_builds_seen(product_id, os, build_id, state) VALUES"
                        "('1', 'windows', 'b1', NULL), ('1', 'windows', 'b2', 'ingested'),"
                        "('2', 'windows', 'c1', 'ingested'), ('2', 'windows', 'c2', 'new')")
                .has_value());
    REQUIRE(migrate(*db, all).has_value());
    auto s =
        db->prepare("SELECT build_id || ':' || coalesce(state, '-') FROM gog_builds_seen ORDER BY build_id");
    REQUIRE(s.has_value());
    std::string got;
    while (s->step().value()) {
        got += s->column_text(0) + " ";
    }
    CHECK(got == "b1:- b2:new c1:ingested c2:new ");
}

TEST_CASE("Migracje 0018: pobrane gry bez planu do pobrania, pozostale bez zmian", "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto all = server_migrations();
    REQUIRE(migrate(*db, all.first(17)).has_value());
    REQUIRE(db->execute(
                  "INSERT INTO gog_products(product_id, kind, owned, current_build_id, plan_download_bytes, "
                  "plan_reused_bytes, plan_total_bytes) VALUES ('1', 'game', 1, 'b1', 700, 0, 900), "
                  "('2', 'game', 1, 'b2', 300, 0, 300)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO gog_builds_seen(product_id, os, build_id, state) VALUES "
                        "('1', 'windows', 'b1', 'ingested'), ('2', 'windows', 'b2', 'new')")
                .has_value());
    REQUIRE(migrate(*db, all).has_value());
    auto s = db->prepare(
        "SELECT plan_download_bytes || '/' || plan_reused_bytes FROM gog_products ORDER BY product_id");
    REQUIRE(s.has_value());
    std::string got;
    while (s->step().value()) {
        got += s->column_text(0) + " ";
    }
    CHECK(got == "0/900 300/0 ");
}

TEST_CASE("Migracje 0019: emulatory z rodzinami i zrodlami z katalogu NXT, dane zostaja",
          "[fast][migrations]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto all = server_migrations();
    REQUIRE(migrate(*db, all.first(18)).has_value());
    REQUIRE(db->execute("INSERT INTO emulators(id, family, source_type, update_policy) VALUES "
                        "('pcsx2', 'pcsx2', 'github_release', 'auto')")
                .has_value());
    REQUIRE(migrate(*db, all).has_value());
    CHECK(db->execute("INSERT INTO emulators(id, family, source_type, update_policy) VALUES "
                      "('eden', 'eden', 'eden_page', 'auto'), ('retroarch', 'retroarch', 'buildbot_nightly', "
                      "'auto'), "
                      "('dolphin', 'dolphin', 'dolphin_cdn', 'auto')")
              .has_value());
    CHECK_FALSE(db->execute("INSERT INTO emulators(id, family, source_type, update_policy) VALUES "
                            "('mame', 'mame', 'github_release', 'auto')")
                    .has_value());  // MAME tylko ręcznie — CHECK zachowany
    auto s = db->prepare("SELECT group_concat(id, ',') FROM (SELECT id FROM emulators ORDER BY id)");
    REQUIRE(s.has_value());
    REQUIRE(s->step().value());
    CHECK(s->column_text(0) == "dolphin,eden,pcsx2,retroarch");
}
