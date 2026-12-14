#include "es/api/enums.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace es::srv::infra;
namespace api = es::api;

#ifndef ES_DOCS_DIR
#error "ES_DOCS_DIR musi wskazywac katalog docs/ (CMake: target_compile_definitions)"
#endif

namespace {

Database migrated_memory() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    const auto v = migrate(*db, server_migrations());
    INFO((v ? std::string() : v.error().message));
    REQUIRE(v.has_value());
    return std::move(*db);
}

std::int64_t scalar(Database& db, Sql sql) {
    auto stmt = db.prepare(sql);
    REQUIRE(stmt.has_value());
    REQUIRE(*stmt->step());
    return stmt->column_int(0);
}

DbErrc exec_code(Database& db, Sql sql) {
    const auto r = db.execute(sql);
    return r ? DbErrc::sql_error
             : r.error().code;  // sql_error tylko jako „brak błędu”: sprawdzamy `ok` osobno
}

bool exec_ok(Database& db, Sql sql) {
    const auto r = db.execute(sql);
    INFO((r ? std::string() : r.error().message));
    return r.has_value();
}

template <class E>
std::string quoted() {
    std::string out;
    for (std::size_t i = 0; i < api::enum_count<E>; ++i) {
        out += (i == 0 ? "'" : ", '");
        out += api::EnumTraits<E>::names[i];
        out += "'";
    }
    return out;
}

std::string table_sql(Database& db, const std::string& table) {
    auto stmt = db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?1");
    REQUIRE(stmt.has_value());
    REQUIRE(stmt->bind_text(1, table));
    REQUIRE(*stmt->step());
    return stmt->column_text(0);
}

std::set<std::string> db_tables(Database& db) {
    auto stmt =
        db.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'");
    REQUIRE(stmt.has_value());
    std::set<std::string> out;
    while (*stmt->step()) {
        out.insert(stmt->column_text(0));
    }
    return out;
}

std::set<std::string> db_columns(Database& db, const std::string& table) {
    auto stmt = db.prepare("SELECT name FROM pragma_table_info(?1)");
    REQUIRE(stmt.has_value());
    REQUIRE(stmt->bind_text(1, table));
    std::set<std::string> out;
    while (*stmt->step()) {
        out.insert(stmt->column_text(0));
    }
    return out;
}

// ------------------------------------------------------------------------------------ parser
// docs/db/server-schema.md
std::string trim(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a])) != 0) {
        ++a;
    }
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])) != 0) {
        --b;
    }
    return s.substr(a, b - a);
}

// Zwraca {tabela -> kolumny} z bloków ``` dokumentu: wpis zaczyna się w kolumnie 0 od `nazwa(`, kontynuacje
// są wcięte.
std::map<std::string, std::set<std::string>> documented_schema() {
    std::ifstream in(std::string(ES_DOCS_DIR) + "/db/server-schema.md");
    REQUIRE(in.is_open());
    std::vector<std::string> entries;
    bool in_fence = false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("```", 0) == 0) {
            in_fence = !in_fence;
            continue;
        }
        if (!in_fence) {
            continue;
        }
        const auto dashes = line.find("--");
        if (dashes != std::string::npos) {
            line.erase(dashes);
        }
        const bool starts_entry = !line.empty() && std::islower(static_cast<unsigned char>(line[0])) != 0 &&
                                  line.find('(') != std::string::npos;
        if (starts_entry) {
            entries.push_back(line);
        } else if (!entries.empty() && !trim(line).empty()) {
            entries.back() += " " + trim(line);
        }
    }

    std::map<std::string, std::set<std::string>> out;
    for (const std::string& entry : entries) {
        const auto open = entry.find('(');
        const std::string name = entry.substr(0, open);
        int depth = 0;
        std::vector<std::string> parts(1);
        for (std::size_t i = open + 1; i < entry.size(); ++i) {
            const char c = entry[i];
            if (c == '(') {
                ++depth;
            } else if (c == ')') {
                if (depth == 0) {
                    break;
                }
                --depth;
            }
            if (c == ',' && depth == 0) {
                parts.emplace_back();
            } else {
                parts.back().push_back(c);
            }
        }
        for (const std::string& raw : parts) {
            const std::string part = trim(raw);
            std::string token;
            for (const char c : part) {
                if (std::islower(static_cast<unsigned char>(c)) != 0 ||
                    std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_') {
                    token.push_back(c);
                } else {
                    break;
                }
            }
            // Wiersze PK(...), UNIQUE(...), IDX(...) zaczynają się wielkimi literami: nie są kolumnami.
            if (!token.empty() && std::islower(static_cast<unsigned char>(part[0])) != 0) {
                out[name].insert(token);
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("Schemat 0001: skrypt nie zostawia nierozwinietych znacznikow enumow", "[fast][schema]") {
    const std::string script = schema_0001_script();
    CHECK(script.find('@') == std::string::npos);
    CHECK(script.find("CHECK(role IN ('admin', 'user'))") != std::string::npos);
}

TEST_CASE("Schemat 0001: tabele i kolumny sa zgodne z docs/db/server-schema.md", "[fast][schema]") {
    Database db = migrated_memory();
    const auto documented = documented_schema();
    REQUIRE(documented.size() > 60);

    std::set<std::string> doc_tables;
    for (const auto& [table, columns] : documented) {
        doc_tables.insert(table);
    }
    CHECK(db_tables(db) == doc_tables);

    for (const auto& [table, columns] : documented) {
        INFO("tabela " << table);
        CHECK(db_columns(db, table) == columns);
    }
}

TEST_CASE("Schemat 0001: CHECK kolumn enumow dokladnie z listy X-macro", "[fast][schema]") {
    Database db = migrated_memory();
    struct Col {
        const char* table;
        const char* column;
        std::string list;
    };
    const std::vector<Col> columns = {
        {"users", "role", quoted<api::UserRole>()},
        {"devices", "state", quoted<api::DeviceState>()},
        {"enroll_pending", "zone", quoted<api::NetworkZone>()},
        {"auth_throttle", "zone", quoted<api::NetworkZone>()},
        {"user_secrets", "provider", quoted<api::UserSecretProvider>()},
        {"games", "source", quoted<api::GameSource>()},
        {"descriptions", "source", quoted<api::DescriptionSource>()},
        {"descriptions", "ref_state", quoted<api::DescriptionRefState>()},
        {"description_choice", "source", quoted<api::DescriptionSource>()},
        {"media_variants", "variant", quoted<api::MediaVariant>()},
        {"game_media", "kind", quoted<api::MediaKind>()},
        {"game_media", "source", quoted<api::MediaSource>()},
        {"user_media_choice", "kind", quoted<api::MediaKind>()},
        {"packages", "kind", quoted<api::PackageKind>()},
        {"package_versions", "state", quoted<api::VersionState>()},
        {"chunks", "comp", quoted<api::ChunkCompression>()},
        {"chunks", "loc_kind", quoted<api::ChunkLocation>()},
        {"gog_account", "state", quoted<api::GogAccountState>()},
        {"gog_extras", "class", quoted<api::ExtrasClass>()},
        {"gog_extras", "decision", quoted<api::ExtrasDecision>()},
        {"library_roots", "kind", quoted<api::LibraryRootKind>()},
        {"file_objects", "state", quoted<api::RootFileState>()},
        {"gog_adoption", "state", quoted<api::ServerJobState>()},
        {"adopt_records", "state", quoted<api::ImportRecordState>()},
        {"rom_identity", "method", quoted<api::RomIdentityMethod>()},
        {"dat_sources", "kind", quoted<api::DatKind>()},
        {"emulators", "family", quoted<api::EmulatorFamily>()},
        {"emulators", "source_type", quoted<api::ReleaseSourceType>()},
        {"emulators", "update_policy", quoted<api::UpdatePolicy>()},
        {"emulator_releases", "channel", quoted<api::ReleaseChannel>()},
        {"emulator_releases", "verified_by", quoted<api::VerificationMethod>()},
        {"emulator_releases", "state", quoted<api::EmulatorReleaseState>()},
        {"emulator_releases", "hold_reason", quoted<api::ReleaseHoldReason>()},
        {"bios_files", "verified", quoted<api::BiosVerification>()},
        {"device_media", "kind", quoted<api::MediaKind>()},
        {"device_media", "source", quoted<api::MediaFetchSource>()},
        {"device_installs", "state", quoted<api::InstallState>()},
        {"device_jobs", "kind", quoted<api::JobKind>()},
        {"device_jobs", "state", quoted<api::JobState>()},
        {"jobs", "kind", quoted<api::ServerJobKind>()},
        {"jobs", "state", quoted<api::ServerJobState>()},
    };
    for (const Col& col : columns) {
        INFO(col.table << "." << col.column);
        const std::string expected = std::string("CHECK(") + col.column + " IN (" + col.list + "))";
        CHECK(table_sql(db, col.table).find(expected) != std::string::npos);
    }
}

TEST_CASE("Schemat 0001: CHECK odrzuca nieznana wartosc enumu, przyjmuje znana", "[fast][schema]") {
    Database db = migrated_memory();
    CHECK(
        exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('aaa', 'h', 'root', 0)") ==
        DbErrc::constraint);
    CHECK(
        exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('aaa', 'h', 'ADMIN', 0)") ==
        DbErrc::constraint);
    CHECK(exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('aaa', 'h', '', 0)") ==
          DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('aaa', 'h', 'admin', 0)"));
    CHECK(exec_ok(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('bbb', 'h', 'user', 0)"));

    CHECK(exec_code(db,
                    "INSERT INTO devices(user_id, state, created_at, name) VALUES(1, 'enabled', 0, 'tv')") ==
          DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO devices(user_id, state, created_at, name) VALUES(1, 'active', 0, 'tv')"));
    // Enum bez NULL w dokumencie jest NOT NULL.
    CHECK(exec_code(db, "INSERT INTO devices(user_id, state, created_at, name) VALUES(1, NULL, 0, 'tv')") ==
          DbErrc::constraint);

    CHECK(exec_code(db, "INSERT INTO games(source, rev) VALUES('epic', 1)") == DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO games(source, rev) VALUES('gog', 1)"));
    CHECK(exec_code(db, "INSERT INTO packages(id, kind) VALUES('x', 'zip')") == DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO packages(id, kind) VALUES('gog:1', 'gog_game')"));
    CHECK(exec_code(db, "INSERT INTO jobs(kind, state) VALUES('gog_check', 'sleeping')") ==
          DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO jobs(kind, state) VALUES('gog_check', 'queued')"));
}

TEST_CASE("Schemat 0001: enum nullable (hold_reason) przyjmuje NULL, ale nie nieznana wartosc",
          "[fast][schema]") {
    Database db = migrated_memory();
    CHECK(exec_ok(db,
                  "INSERT INTO emulators(id, family, source_type, update_policy) "
                  "VALUES('rarch', 'retroarch', 'github_release', 'auto')"));
    CHECK(exec_ok(
        db,
        "INSERT INTO emulator_releases(emulator_id, channel, version, sha256, verified_by, state) "
        "VALUES('rarch', 'stable', '1.0', "
        "x'0000000000000000000000000000000000000000000000000000000000000000', 'github_digest', 'approved')"));
    CHECK(
        exec_code(db,
                  "INSERT INTO emulator_releases(emulator_id, channel, version, sha256, verified_by, state, "
                  "hold_reason) VALUES('rarch', 'stable', '1.1', "
                  "x'0000000000000000000000000000000000000000000000000000000000000000', 'github_digest', "
                  "'pending_approval', "
                  "'bored')") == DbErrc::constraint);
}

TEST_CASE("Schemat 0001: MAME ma wylacznie reczna polityke aktualizacji", "[fast][schema]") {
    Database db = migrated_memory();
    CHECK(exec_code(db,
                    "INSERT INTO emulators(id, family, source_type, update_policy) "
                    "VALUES('mame', 'mame', 'buildbot_stable', 'auto')") == DbErrc::constraint);
    CHECK(exec_ok(db,
                  "INSERT INTO emulators(id, family, source_type, update_policy) "
                  "VALUES('mame', 'mame', 'buildbot_stable', 'manual')"));
}

TEST_CASE("Schemat 0001: klucze obce dzialaja, kaskady zgodne z dokumentem", "[fast][schema]") {
    Database db = migrated_memory();
    CHECK(exec_code(db,
                    "INSERT INTO devices(user_id, state, created_at, name) VALUES(404, 'active', 0, 'tv')") ==
          DbErrc::constraint);

    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(10, 1, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0101010101010101010101010101010101010101010101010101010101010101', 10, 5)"));
    REQUIRE(exec_ok(db, "INSERT INTO play_sessions(device_id, client_session_id) VALUES(10, 1)"));
    CHECK(exec_code(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0202020202020202020202020202020202020202020202020202020202020202', 11, 0)") ==
          DbErrc::constraint);

    // Usunięcie konta kaskadowo usuwa urządzenia, a z nich tokeny i sesje (ON DELETE CASCADE).
    REQUIRE(exec_ok(db, "DELETE FROM users WHERE id = 1"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM devices") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM play_sessions") == 0);
}

TEST_CASE("Schemat 0001: fetched_by usuwanego konta zamienia sie w NULL (ON DELETE SET NULL)",
          "[fast][schema]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(db, "INSERT INTO games(id, source, rev) VALUES(1, 'gog', 1)"));
    REQUIRE(exec_ok(db, "INSERT INTO media(id) VALUES(1)"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO game_media(game_id, kind, media_id, source, fetched_by) "
                    "VALUES(1, 'cover', 1, 'manual', 1)"));
    REQUIRE(exec_ok(db, "DELETE FROM users WHERE id = 1"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM game_media WHERE fetched_by IS NULL") == 1);
}

TEST_CASE("Schemat 0001: ograniczenia unikalnosci z dokumentu", "[fast][schema]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(db,
                    "INSERT INTO users(login, pw_hash, role, steam_id64, created_at) VALUES('aaa', 'h', "
                    "'user', '76', 0)"));
    CHECK(
        exec_code(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('aaa', 'h', 'user', 0)") ==
        DbErrc::constraint);
    CHECK(exec_code(db,
                    "INSERT INTO users(login, pw_hash, role, steam_id64, created_at) VALUES('bbb', 'h', "
                    "'user', '76', 0)") == DbErrc::constraint);
    // Dwa konta bez Steam (NULL) są dozwolone.
    CHECK(exec_ok(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('ccc', 'h', 'user', 0)"));
    CHECK(exec_ok(db, "INSERT INTO users(login, pw_hash, role, created_at) VALUES('ddd', 'h', 'user', 0)"));

    // `gog_account` i `gog_adoption` mają jeden wiersz (id = 1).
    CHECK(exec_code(db, "INSERT INTO gog_account(id, state) VALUES(2, 'connected')") == DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO gog_account(id, state) VALUES(1, 'connected')"));

    // Korzeń `gog` może być tylko jeden; korzeni `roms` może być wiele.
    CHECK(exec_ok(db, "INSERT INTO library_roots(kind, path) VALUES('gog', 'E:/g')"));
    CHECK(exec_code(db, "INSERT INTO library_roots(kind, path) VALUES('gog', 'E:/g2')") ==
          DbErrc::constraint);
    CHECK(exec_ok(db, "INSERT INTO library_roots(kind, path) VALUES('roms', 'E:/r1')"));
    CHECK(exec_ok(db, "INSERT INTO library_roots(kind, path) VALUES('roms', 'E:/r2')"));
}

TEST_CASE("Schemat 0001: change_log trzyma jeden wiersz na encje i rosnace rev", "[fast][schema]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(db, "INSERT INTO change_log(entity, entity_id, op) VALUES('game', 1, 'upsert')"));
    CHECK(exec_code(db, "INSERT INTO change_log(entity, entity_id, op) VALUES('game', 1, 'upsert')") ==
          DbErrc::constraint);
    REQUIRE(exec_ok(db, "DELETE FROM change_log WHERE entity = 'game' AND entity_id = 1"));
    REQUIRE(exec_ok(db, "INSERT INTO change_log(entity, entity_id, op) VALUES('game', 1, 'upsert')"));
    // AUTOINCREMENT: rev nie wraca do usuniętej wartości.
    CHECK(scalar(db, "SELECT rev FROM change_log WHERE entity_id = 1") == 2);
}

TEST_CASE("Schemat 0001: kontrola kluczy obcych na pustej bazie nic nie zglasza", "[fast][schema]") {
    Database db = migrated_memory();
    auto stmt = db.prepare("PRAGMA foreign_key_check");
    REQUIRE(stmt.has_value());
    CHECK_FALSE(*stmt->step());
    auto integrity = db.query_text("PRAGMA integrity_check");
    REQUIRE(integrity.has_value());
    CHECK(integrity->value_or("") == "ok");
}

TEST_CASE("Schemat 0001: tytuly gier z apostrofem i ;-- trafiaja do tabeli games jako dane",
          "[fast][schema][sql]") {
    Database db = migrated_memory();
    auto ins = db.prepare("INSERT INTO games(source, title, sort_title, rev) VALUES('gog', ?1, ?1, 1)");
    REQUIRE(ins.has_value());
    for (const std::string title :
         {"Baldur's Gate", "The \"Best\" Game", "x;--", "'); DROP TABLE games;--"}) {
        REQUIRE(ins->bind_text(1, title));
        REQUIRE(ins->step().has_value());
        REQUIRE(ins->reset().has_value());
    }
    CHECK(scalar(db, "SELECT COUNT(*) FROM games") == 4);
    auto find = db.prepare("SELECT title FROM games WHERE title = ?1");
    REQUIRE(find.has_value());
    REQUIRE(find->bind_text(1, "'); DROP TABLE games;--"));
    REQUIRE(*find->step());
    CHECK(find->column_text(0) == "'); DROP TABLE games;--");
}

TEST_CASE("Migracja 0011: exclude_auto -> include, decyzje administratora bez zmian, nowy CHECK",
          "[fast][schema]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations().first(10)).has_value());
    // Tabela jak przed 5c-12 (CHECK z dawną wartością `exclude_auto`).
    REQUIRE(exec_ok(*db, "DROP TABLE gog_extras"));
    REQUIRE(exec_ok(
        *db,
        "CREATE TABLE gog_extras(product_id TEXT NOT NULL, extra_id TEXT NOT NULL, name TEXT, type TEXT, "
        "size INTEGER, md5 BLOB, class TEXT NOT NULL, decision TEXT NOT NULL CHECK(decision IN "
        "('include','exclude_auto','include_admin','exclude_admin')), admin_override INTEGER DEFAULT 0, "
        "PRIMARY KEY(product_id, extra_id)) WITHOUT ROWID"));
    REQUIRE(exec_ok(*db,
                    "INSERT INTO gog_extras(product_id, extra_id, class, decision, admin_override) VALUES "
                    "('1', 'a', 'patch', 'exclude_auto', 0), ('1', 'b', 'manual', 'exclude_admin', 1)"));
    REQUIRE(migrate(*db, server_migrations()).has_value());
    CHECK(scalar(*db, "SELECT COUNT(*) FROM gog_extras WHERE extra_id = 'a' AND decision = 'include'") == 1);
    CHECK(scalar(*db,
                 "SELECT COUNT(*) FROM gog_extras WHERE extra_id = 'b' AND decision = 'exclude_admin' "
                 "AND admin_override = 1") == 1);
    CHECK(exec_code(*db, "UPDATE gog_extras SET decision = 'exclude_auto' WHERE extra_id = 'a'") ==
          DbErrc::constraint);
    CHECK(exec_ok(*db, "UPDATE gog_extras SET decision = 'pending' WHERE extra_id = 'a'"));
}
