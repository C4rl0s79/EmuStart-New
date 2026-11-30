#include "temp_dir.hpp"

#include "es/srv/infra/sqlite.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <type_traits>
#include <vector>

using namespace es::srv::infra;

namespace {

Database open_memory() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    return std::move(*db);
}

void run(Database& db, Sql sql) {
    const auto r = db.execute(sql);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
}

}  // namespace

TEST_CASE("SQLite: wiazanie wartosci i odczyt kolumn", "[fast][sqlite]") {
    Database db = open_memory();
    run(db, "CREATE TABLE t(id INTEGER PRIMARY KEY, n INTEGER, s TEXT, b BLOB)");

    auto ins = db.prepare("INSERT INTO t(n, s, b) VALUES(?1, ?2, ?3)");
    REQUIRE(ins.has_value());
    const std::array<std::byte, 3> blob{std::byte{0}, std::byte{0xFF}, std::byte{7}};
    REQUIRE(ins->bind_int(1, -42));
    REQUIRE(ins->bind_text(2, "zażółć gęślą"));
    REQUIRE(ins->bind_blob(3, blob));
    auto done = ins->step();
    REQUIRE(done.has_value());
    CHECK_FALSE(*done);
    CHECK(db.last_insert_rowid() == 1);
    CHECK(db.changes() == 1);

    auto sel = db.prepare("SELECT n, s, b, NULL FROM t WHERE id = ?1");
    REQUIRE(sel.has_value());
    REQUIRE(sel->bind_int(1, 1));
    auto row = sel->step();
    REQUIRE(row.has_value());
    REQUIRE(*row);
    CHECK(sel->column_count() == 4);
    CHECK(sel->column_int(0) == -42);
    CHECK(sel->column_text(1) == "zażółć gęślą");
    CHECK(sel->column_blob(2) == std::vector<std::byte>(blob.begin(), blob.end()));
    CHECK(sel->column_is_null(3));
    CHECK_FALSE(sel->column_is_null(0));
}

TEST_CASE("SQLite: pusty blob i pusty tekst nie zamieniaja sie w NULL", "[fast][sqlite]") {
    Database db = open_memory();
    run(db, "CREATE TABLE t(s TEXT, b BLOB)");
    auto ins = db.prepare("INSERT INTO t VALUES(?1, ?2)");
    REQUIRE(ins.has_value());
    REQUIRE(ins->bind_text(1, ""));
    REQUIRE(ins->bind_blob(2, {}));
    REQUIRE(ins->step().has_value());
    auto sel = db.prepare("SELECT s IS NULL, b IS NULL, length(b) FROM t");
    REQUIRE(sel.has_value());
    REQUIRE(*sel->step());
    CHECK(sel->column_int(0) == 0);
    CHECK(sel->column_int(1) == 0);
    CHECK(sel->column_int(2) == 0);
}

TEST_CASE("SQLite R3-17: tytuly z apostrofem, cudzyslowem i ;-- sa zwyklymi danymi", "[fast][sqlite][sql]") {
    Database db = open_memory();
    run(db, "CREATE TABLE games(id INTEGER PRIMARY KEY, title TEXT)");
    const std::array<std::string, 6> titles{
        "It's a game",        "Say \"hello\"", "a; DROP TABLE games;--", "'); DELETE FROM games;--",
        "100% \\ _ wildcard", "x' OR '1'='1"};
    auto ins = db.prepare("INSERT INTO games(title) VALUES(?1)");
    REQUIRE(ins.has_value());
    for (const std::string& title : titles) {
        REQUIRE(ins->bind_text(1, title));
        REQUIRE(ins->step().has_value());
        REQUIRE(ins->reset().has_value());
    }
    auto count = db.prepare("SELECT COUNT(*) FROM games");
    REQUIRE(count.has_value());
    REQUIRE(*count->step());
    CHECK(count->column_int(0) == static_cast<std::int64_t>(titles.size()));

    // Wyszukiwanie po tytule tez jest parametrem: ' OR '1'='1 nie zwraca wszystkich wierszy.
    auto find = db.prepare("SELECT id FROM games WHERE title = ?1");
    REQUIRE(find.has_value());
    REQUIRE(find->bind_text(1, "x' OR '1'='1"));
    REQUIRE(*find->step());
    CHECK(find->column_int(0) == 6);
    CHECK_FALSE(*find->step());
}

TEST_CASE("SQLite: blad skladni i brak tabeli to sql_error", "[fast][sqlite]") {
    Database db = open_memory();
    const auto syntax = db.prepare("SELEKT 1");
    REQUIRE_FALSE(syntax.has_value());
    CHECK(syntax.error().code == DbErrc::sql_error);
    const auto missing = db.prepare("SELECT * FROM nie_ma");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == DbErrc::sql_error);
}

TEST_CASE("SQLite: naruszenia ograniczen to constraint", "[fast][sqlite]") {
    Database db = open_memory();
    run(db, "CREATE TABLE p(id INTEGER PRIMARY KEY)");
    run(db,
        "CREATE TABLE c(id INTEGER PRIMARY KEY, p INTEGER NOT NULL REFERENCES p(id), v TEXT UNIQUE, "
        "k TEXT CHECK(k IN ('a','b')))");
    run(db, "INSERT INTO p(id) VALUES(1)");

    const auto fk = db.execute("INSERT INTO c(p) VALUES(99)");
    REQUIRE_FALSE(fk.has_value());
    CHECK(fk.error().code == DbErrc::constraint);

    const auto not_null = db.execute("INSERT INTO c(p) VALUES(NULL)");
    REQUIRE_FALSE(not_null.has_value());
    CHECK(not_null.error().code == DbErrc::constraint);

    run(db, "INSERT INTO c(p, v) VALUES(1, 'x')");
    const auto unique = db.execute("INSERT INTO c(p, v) VALUES(1, 'x')");
    REQUIRE_FALSE(unique.has_value());
    CHECK(unique.error().code == DbErrc::constraint);

    const auto check = db.execute("INSERT INTO c(p, k) VALUES(1, 'z')");
    REQUIRE_FALSE(check.has_value());
    CHECK(check.error().code == DbErrc::constraint);
}

TEST_CASE("SQLite: zly indeks parametru to misuse", "[fast][sqlite]") {
    Database db = open_memory();
    auto stmt = db.prepare("SELECT ?1");
    REQUIRE(stmt.has_value());
    const auto r = stmt->bind_int(2, 1);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::misuse);
    CHECK_FALSE(stmt->bind_int(0, 1).has_value());
}

TEST_CASE("SQLite: transakcja bez commit jest wycofywana, z commit zapisana", "[fast][sqlite]") {
    Database db = open_memory();
    run(db, "CREATE TABLE t(v INTEGER)");
    {
        auto tx = db.begin();
        REQUIRE(tx.has_value());
        run(db, "INSERT INTO t VALUES(1)");
    }  // ROLLBACK
    auto count = db.prepare("SELECT COUNT(*) FROM t");
    REQUIRE(count.has_value());
    REQUIRE(*count->step());
    CHECK(count->column_int(0) == 0);
    REQUIRE(count->reset().has_value());

    {
        auto tx = db.begin();
        REQUIRE(tx.has_value());
        run(db, "INSERT INTO t VALUES(1)");
        REQUIRE(tx->commit().has_value());
        CHECK_FALSE(tx->commit().has_value());  // drugi commit to misuse
    }
    REQUIRE(*count->step());
    CHECK(count->column_int(0) == 1);
}

TEST_CASE("SQLite: otwarcie nieistniejacego katalogu i pliku tylko do odczytu", "[fast][sqlite]") {
    const testing::TempDir dir;
    const auto bad = Database::open(dir.file("brak_katalogu") / "db.sqlite");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == DbErrc::open_failed);
    const auto ro = Database::open_read_only(dir.file("nie_ma.sqlite"));
    REQUIRE_FALSE(ro.has_value());
    CHECK(ro.error().code == DbErrc::open_failed);
}

TEST_CASE("SQLite: klucze obce wlaczone po otwarciu, user_version startuje od 0", "[fast][sqlite]") {
    Database db = open_memory();
    const auto fk = db.query_text("PRAGMA foreign_keys");
    REQUIRE(fk.has_value());
    CHECK(fk->value_or("") == "1");
    const auto v = db.user_version();
    REQUIRE(v.has_value());
    CHECK(*v == 0);
}

TEST_CASE("SQLite: Sql nie powstaje z napisu z czasu dzialania", "[fast][sqlite]") {
    // Sprawdzane w czasie kompilacji (static_assert w naglowku); tu tylko dokumentujemy kontrakt.
    STATIC_REQUIRE_FALSE(std::is_convertible_v<std::string, Sql>);
    STATIC_REQUIRE_FALSE(std::is_convertible_v<const char*, Sql>);
}
