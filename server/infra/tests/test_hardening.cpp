// Utwardzenie Etapu 3.0 z przeglądu bezpieczeństwa: triggery unieważniania tokenów (R3-07), długość hashy
// SHA-256, NOT NULL w tabelach kont, tożsamość pliku bazy (application_id) i odrzucanie specjalnych nazw.
#include "temp_dir.hpp"

#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

using namespace es::srv::infra;
namespace fs = std::filesystem;

namespace {

template <class T>
DbErrc code_of(const DbResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

bool exec_ok(Database& db, Sql sql) {
    return db.execute(sql).has_value();
}

DbErrc exec_code(Database& db, Sql sql) {
    return code_of(db.execute(sql));
}

std::int64_t scalar(Database& db, Sql sql) {
    auto stmt = db.prepare(sql);
    REQUIRE(stmt.has_value());
    auto row = stmt->step();
    REQUIRE(row.has_value());
    REQUIRE(*row);
    return stmt->column_int(0);
}

Database migrated_memory() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

// Konto 1 z urządzeniami 10 i 11 (aktywne), każde z jednym tokenem; konto 2 z urządzeniem 20 i tokenem.
Database with_tokens() {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(2, 'bbb', 'h', 'user', 0)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(10, 1, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(11, 1, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(20, 2, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(
        db, "INSERT INTO access_tokens(token_hash, device_id, expires_at) VALUES(zeroblob(32), 10, 9)"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0101010101010101010101010101010101010101010101010101010101010101', 11, 9)"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0202020202020202020202020202020202020202020202020202020202020202', 20, 9)"));
    return db;
}

std::map<std::string, std::string> snapshot(const fs::path& dir) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::directory_iterator(dir)) {
        out[entry.path().filename().string()] = testing::read_file(entry.path());
    }
    return out;
}

}  // namespace

// ------------------------------------------------------------------------------------- triggery (R3-07)
TEST_CASE("Utwardzenie: uniewaznienie urzadzenia usuwa tylko jego tokeny", "[fast][schema][hardening]") {
    Database db = with_tokens();
    // revoked_at bez zmiany stanu jest sprzeczne (CHECK), wiec uniewaznienie ustawia oba pola.
    CHECK(exec_code(db, "UPDATE devices SET revoked_at = 5 WHERE id = 10") == DbErrc::constraint);
    REQUIRE(exec_ok(db, "UPDATE devices SET revoked_at = 5, state = 'revoked' WHERE id = 10"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens WHERE device_id = 10") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 2);
}

TEST_CASE("Utwardzenie: stan urzadzenia inny niz active usuwa jego tokeny", "[fast][schema][hardening]") {
    Database db = with_tokens();
    REQUIRE(exec_ok(db, "UPDATE devices SET state = 'revoked' WHERE id = 11"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens WHERE device_id = 11") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 2);
}

TEST_CASE("Utwardzenie: zwykla zmiana urzadzenia nie rusza tokenow", "[fast][schema][hardening]") {
    Database db = with_tokens();
    REQUIRE(exec_ok(db, "UPDATE devices SET last_seen = 7, name = 'tv' WHERE id = 10"));
    REQUIRE(exec_ok(db, "UPDATE devices SET state = 'active' WHERE id = 10"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 3);
}

TEST_CASE("Utwardzenie: wylaczenie konta usuwa tokeny wszystkich jego urzadzen",
          "[fast][schema][hardening]") {
    Database db = with_tokens();
    REQUIRE(exec_ok(db, "UPDATE users SET disabled_at = 5 WHERE id = 1"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens WHERE device_id IN (10, 11)") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens WHERE device_id = 20") == 1);
}

TEST_CASE("Utwardzenie: trigger dziala w transakcji i cofa sie razem z ROLLBACK",
          "[fast][schema][hardening]") {
    Database db = with_tokens();
    {
        auto tx = db.begin();
        REQUIRE(tx.has_value());
        REQUIRE(exec_ok(db, "UPDATE users SET disabled_at = 5 WHERE id = 1"));
        CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 1);
    }  // ROLLBACK
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 3);
}

// ------------------------------------------------------------------------------ hashe i NOT NULL
TEST_CASE("Utwardzenie: kolumny SHA-256 przyjmuja tylko 32 bajty albo NULL", "[fast][schema][hardening]") {
    Database db = with_tokens();
    CHECK(
        exec_code(
            db, "INSERT INTO access_tokens(token_hash, device_id, expires_at) VALUES(zeroblob(31), 10, 9)") ==
        DbErrc::constraint);
    CHECK(
        exec_code(
            db, "INSERT INTO access_tokens(token_hash, device_id, expires_at) VALUES(zeroblob(33), 10, 9)") ==
        DbErrc::constraint);
    // Hash zapisany jako tekst szesnastkowy (64 znaki) to błąd programisty, nie 32 bajty.
    CHECK(exec_code(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) VALUES("
                    "'0303030303030303030303030303030303030303030303030303030303030303', 10, 9)") ==
          DbErrc::constraint);
    CHECK(exec_code(db, "UPDATE devices SET token_hash = zeroblob(16) WHERE id = 10") == DbErrc::constraint);
    CHECK(exec_ok(db, "UPDATE devices SET token_hash = NULL WHERE id = 10"));
    CHECK(exec_ok(db, "UPDATE devices SET token_hash = zeroblob(32) WHERE id = 10"));
}

TEST_CASE("Utwardzenie: wymagane czasy i liczniki blokad", "[fast][schema][hardening]") {
    Database db = with_tokens();
    CHECK(exec_code(db, "INSERT INTO users(login, pw_hash, role) VALUES('ccc', 'h', 'user')") ==
          DbErrc::constraint);
    CHECK(exec_code(db, "INSERT INTO devices(user_id, state, name) VALUES(1, 'active', 'tv')") ==
          DbErrc::constraint);
    CHECK(exec_code(db,
                    "INSERT INTO access_tokens(token_hash, device_id) "
                    "VALUES(x'0404040404040404040404040404040404040404040404040404040404040404', 10)") ==
          DbErrc::constraint);
    CHECK(exec_code(db,
                    "INSERT INTO enroll_codes(code_hash, user_id, created_by, created_at) "
                    "VALUES(zeroblob(32), 1, 'local:x', 0)") == DbErrc::constraint);
    REQUIRE(exec_ok(db, "INSERT INTO auth_throttle(zone, addr, login) VALUES('public', '1.2.3.4', '')"));
    CHECK(scalar(db, "SELECT fails + window_start + blocked_until + block_level FROM auth_throttle") == 0);
    CHECK(exec_code(db, "UPDATE auth_throttle SET blocked_until = NULL") == DbErrc::constraint);
}

TEST_CASE("Utwardzenie: usuniecie urzadzenia zeruje enroll_pending.device_id", "[fast][schema][hardening]") {
    Database db = with_tokens();
    REQUIRE(
        exec_ok(db,
                "INSERT INTO enroll_pending(id, user_id, poll_hash, zone, created_at, expires_at, device_id, "
                "device_name) VALUES(1, 1, zeroblob(32), 'private', 0, 9, 10, 'tv')"));
    REQUIRE(exec_ok(db, "DELETE FROM devices WHERE id = 10"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM enroll_pending WHERE id = 1 AND device_id IS NULL") == 1);
}

// ------------------------------------------------------------------------------- tożsamość pliku
TEST_CASE("Utwardzenie: migracja ustawia application_id serwera", "[fast][migrations][hardening]") {
    Database db = migrated_memory();
    CHECK(scalar(db, "PRAGMA application_id") == kApplicationId);
}

TEST_CASE("Utwardzenie: obcy plik nie jest migrowany ani zmieniany", "[fast][migrations][hardening]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");

    SECTION("wersja > 0 z innym application_id") {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA application_id = 42"));
        REQUIRE(exec_ok(*db, "PRAGMA user_version = 1"));
    }
    SECTION("wersja > 0 bez application_id") {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA user_version = 1"));
    }
    SECTION("wersja 0 z innym application_id") {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA application_id = 42"));
    }
    SECTION("ujemna wersja") {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA application_id = 1163087409"));
        REQUIRE(exec_ok(*db, "PRAGMA user_version = -1"));
    }
    const auto before = snapshot(dir.path());
    CHECK(code_of(open_and_migrate(file)) == DbErrc::foreign_database);
    CHECK(snapshot(dir.path()) == before);  // także bez nowych plików -wal i -shm
}

TEST_CASE("Utwardzenie: migrate() na obcym polaczeniu tez odmawia", "[fast][migrations][hardening]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE cudza(x INTEGER)"));
    CHECK(code_of(migrate(*db, server_migrations())) == DbErrc::foreign_database);
    CHECK(scalar(*db, "SELECT COUNT(*) FROM sqlite_master") == 1);
}

TEST_CASE("Utwardzenie: ponowne otwarcie wlasnej bazy dziala", "[fast][migrations][hardening]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    REQUIRE(open_and_migrate(file).has_value());
    auto again = open_and_migrate(file);
    REQUIRE(again.has_value());
    CHECK(scalar(*again, "PRAGMA application_id") == kApplicationId);
}

// --------------------------------------------------------------------------------- nazwy plików
TEST_CASE("Utwardzenie: pusta nazwa, :memory: i URI file: sa odrzucone", "[fast][sqlite][hardening]") {
    const testing::TempDir dir;
    for (const fs::path& name : {fs::path(), fs::path(":memory:"), fs::path("file:x.sqlite"),
                                 fs::path("file:x.sqlite?mode=memory")}) {
        INFO(name.string());
        CHECK(code_of(Database::open(name)) == DbErrc::open_failed);
        CHECK(code_of(Database::open_read_only(name)) == DbErrc::open_failed);
        CHECK(code_of(open_and_migrate(name)) == DbErrc::open_failed);
    }
    CHECK(fs::is_empty(dir.path()));
}

TEST_CASE("Utwardzenie: polaczenie ma wlaczone klucze obce", "[fast][sqlite][hardening]") {
    const testing::TempDir dir;
    auto db = Database::open(dir.file("x.sqlite"));
    REQUIRE(db.has_value());
    CHECK(scalar(*db, "PRAGMA foreign_keys") == 1);
}

// ---------------------------------------------------------------------------- po code review PR #4
TEST_CASE("Utwardzenie: login i nazwa urzadzenia zgodne z kontraktem API", "[fast][schema][hardening]") {
    Database db = with_tokens();
    CHECK(exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('ab', 'h', 'user', 0)") ==
          DbErrc::constraint);
    CHECK(
        exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('Jan', 'h', 'user', 0)") ==
        DbErrc::constraint);
    CHECK(exec_ok(db,
                  "INSERT INTO users(login, pw_hash, role, created_at) VALUES('jan.k_1-x', 'h', 'user', 0)"));
    CHECK(exec_code(db, "INSERT INTO devices(user_id, state, created_at, name) VALUES(1, 'active', 0, '')") ==
          DbErrc::constraint);
    CHECK(exec_code(db, "INSERT INTO devices(user_id, state, created_at) VALUES(1, 'active', 0)") ==
          DbErrc::constraint);
}

TEST_CASE("Utwardzenie: usuniecie konta kasuje jego wybory emulatorow", "[fast][schema][hardening]") {
    Database db = with_tokens();
    REQUIRE(
        exec_ok(db, "INSERT INTO user_system_choice(user_id, system_id, choice_key) VALUES(2, 'snes', 'k')"));
    REQUIRE(exec_ok(db, "DELETE FROM users WHERE id = 2"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM user_system_choice") == 0);
}
