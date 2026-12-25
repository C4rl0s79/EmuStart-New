// Przypadki brzegowe warstwy SQLite serwera (THREAT-MODEL R3-17 i odporność migracji): migracja przerwana,
// baza uszkodzona albo obca, akcje kluczy obcych zgodne z dokumentem, wiązanie wartości granicznych.
#include "temp_dir.hpp"

#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

using namespace es::srv::infra;
namespace fs = std::filesystem;

#ifndef ES_DOCS_DIR
#error "ES_DOCS_DIR musi wskazywac katalog docs/ (CMake: target_compile_definitions)"
#endif

namespace {

std::string script_a() {
    return "CREATE TABLE a(id INTEGER PRIMARY KEY);";
}
std::string script_b() {
    return "CREATE TABLE b(id INTEGER PRIMARY KEY);";
}
std::string script_b_broken() {
    return "CREATE TABLE b(id INTEGER PRIMARY KEY); CREATE TABLE a(id INTEGER);";  // `a` już istnieje
}
std::string script_b_fixed() {
    return "CREATE TABLE b(id INTEGER PRIMARY KEY); INSERT INTO a VALUES(1);";
}

// `.error()` na wartości (nie błędzie) to UB / asercja STL: najpierw wymagamy porażki.
template <class T>
DbErrc code_of(const DbResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

std::int64_t version_of(Database& db) {
    const auto v = db.user_version();
    REQUIRE(v.has_value());
    return *v;
}

std::int64_t scalar(Database& db, Sql sql) {
    auto stmt = db.prepare(sql);
    REQUIRE(stmt.has_value());
    REQUIRE(*stmt->step());
    return stmt->column_int(0);
}

bool table_exists(Database& db, const std::string& name) {
    auto stmt = db.prepare("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?1");
    REQUIRE(stmt.has_value());
    REQUIRE(stmt->bind_text(1, name));
    REQUIRE(*stmt->step());
    return stmt->column_int(0) == 1;
}

bool exec_ok(Database& db, Sql sql) {
    const auto r = db.execute(sql);
    INFO((r ? std::string() : r.error().message));
    return r.has_value();
}

DbErrc exec_code(Database& db, Sql sql) {
    const auto r = db.execute(sql);
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

void write_bytes(const fs::path& file, const std::string& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Przywraca prawa zapisu, żeby TempDir mógł usunąć plik.
struct WritableOnExit {
    fs::path file;
    ~WritableOnExit() {
        std::error_code ec;
        fs::permissions(file, fs::perms::owner_write, fs::perm_options::add, ec);
    }
};

}  // namespace

// ------------------------------------------------------------------------------ migracja przerwana
TEST_CASE(
    "Migracje krawedzie: nieudana migracja 2 na pliku zostawia wersje 1, a poprawiona dziala po ponownym "
    "otwarciu",
    "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    const std::array<Migration, 2> broken{{{1, "a", &script_a}, {2, "b", &script_b_broken}}};
    const std::array<Migration, 2> fixed{{{1, "a", &script_a}, {2, "b", &script_b_fixed}}};
    {
        const auto failed = open_and_migrate(file, broken);
        REQUIRE_FALSE(failed.has_value());
        CHECK(failed.error().code == DbErrc::migration_failed);
        CHECK(failed.error().message.find("migracja 2") != std::string::npos);
    }
    // Plik po nieudanej migracji: wersja 1, tabela `b` z wycofanej migracji nie istnieje.
    {
        auto ro = Database::open_read_only(file);
        REQUIRE(ro.has_value());
        CHECK(version_of(*ro) == 1);
        CHECK(table_exists(*ro, "a"));
        CHECK_FALSE(table_exists(*ro, "b"));
    }
    auto db = open_and_migrate(file, fixed);
    INFO((db ? std::string() : db.error().message));
    REQUIRE(db.has_value());
    CHECK(version_of(*db) == 2);
    CHECK(table_exists(*db, "b"));
    CHECK(scalar(*db, "SELECT COUNT(*) FROM a") == 1);
}

TEST_CASE(
    "Migracje krawedzie: obraz pliku z przerwanej transakcji migracji (crash przed COMMIT) migruje poprawnie",
    "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto live = dir.file("live.sqlite");
    const std::array<Migration, 1> v1{{{1, "a", &script_a}}};
    const std::array<Migration, 2> v2{{{1, "a", &script_a}, {2, "b", &script_b}}};

    const auto crash = dir.file("crash.sqlite");
    {
        auto db = open_and_migrate(live, v1);
        REQUIRE(db.has_value());
        auto tx = db->begin();
        REQUIRE(tx.has_value());
        REQUIRE(exec_ok(*db, "CREATE TABLE b(id INTEGER PRIMARY KEY)"));
        REQUIRE(exec_ok(*db, "PRAGMA user_version = 2"));
        // Zdjecie plikow w chwili "awarii": transakcja otwarta, nic nie zatwierdzone (bez pliku -shm: po
        // awarii SQLite odbudowuje indeks WAL z samego pliku -wal).
        fs::copy_file(live, crash);
        std::error_code ec;
        if (fs::exists(dir.file("live.sqlite-wal"))) {
            fs::copy_file(dir.file("live.sqlite-wal"), dir.file("crash.sqlite-wal"), ec);
        }
    }  // ~Transaction: ROLLBACK zywego polaczenia

    auto recovered = open_and_migrate(crash, v2);
    INFO((recovered ? std::string() : recovered.error().message));
    REQUIRE(recovered.has_value());
    CHECK(version_of(*recovered) == 2);
    CHECK(table_exists(*recovered, "a"));
    CHECK(table_exists(*recovered, "b"));
    CHECK(recovered->query_text("PRAGMA integrity_check")->value_or("") == "ok");
}

// ------------------------------------------------------------------------- baza uszkodzona i obca
TEST_CASE("Migracje krawedzie: pusty plik (0 bajtow) to poprawna nowa baza", "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("pusty.sqlite");
    write_bytes(file, "");
    auto db = open_and_migrate(file);
    REQUIRE(db.has_value());
    CHECK(version_of(*db) == latest_version(server_migrations()));
}

TEST_CASE("Migracje krawedzie: sciety plik bazy to blad, a nie sukces ani crash",
          "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    {
        auto db = open_and_migrate(file);
        REQUIRE(db.has_value());
    }
    std::string bytes = testing::read_file(file);
    REQUIRE(bytes.size() > 8192);
    for (const std::size_t keep : {std::size_t{100}, bytes.size() / 2, bytes.size() - 3 * 4096}) {
        INFO("zachowane bajty: " << keep << " z " << bytes.size());
        const auto cut = dir.file("cut_" + std::to_string(keep) + ".sqlite");
        write_bytes(cut, bytes.substr(0, keep));
        auto r = open_and_migrate(cut);
        INFO((r ? std::string() : r.error().message));
        REQUIRE_FALSE(r.has_value());  // "database disk image is malformed", nie crash i nie "migracja udana"
        CHECK(r.error().code == DbErrc::sql_error);
    }
}

TEST_CASE("Migracje krawedzie: naglowek poprawny, a strony wypelnione smieciami to nie jest zdrowa baza",
          "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    {
        auto db = open_and_migrate(file);
        REQUIRE(db.has_value());
    }
    std::string bytes = testing::read_file(file);
    REQUIRE(bytes.size() > 16384);
    // Nagłówek (100 B) zostaje, reszta strony 1 (sqlite_master) i dalsze strony to 0xFF.
    std::fill(bytes.begin() + 100, bytes.end(), '\xFF');
    write_bytes(file, bytes);
    const auto r = open_and_migrate(file);
    INFO((r ? std::string() : r.error().message));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::sql_error);
}

TEST_CASE("Migracje krawedzie: obca baza z tabela `users` nie jest nadpisana, a dane zostaja",
          "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("obca.sqlite");
    {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "CREATE TABLE users(imie TEXT)"));
        REQUIRE(exec_ok(*db, "INSERT INTO users VALUES('Ala')"));
    }
    const auto r = open_and_migrate(file);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::foreign_database);
    auto db = Database::open(file);
    REQUIRE(db.has_value());
    CHECK(version_of(*db) == 0);
    CHECK(scalar(*db, "SELECT COUNT(*) FROM users") == 1);
    CHECK_FALSE(table_exists(*db, "devices"));  // zaden fragment schematu nie zostal
    CHECK_FALSE(table_exists(*db, "change_log"));
}

TEST_CASE("Migracje krawedzie: user_version na granicy int32 jest nowszy niz kod",
          "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("server.sqlite");
    {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA application_id = 1163087409"));
        REQUIRE(exec_ok(*db, "PRAGMA user_version = 2147483647"));
    }
    const std::string before = testing::read_file(file);
    const auto r = open_and_migrate(file);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::schema_too_new);
    CHECK(r.error().message.find("2147483647") != std::string::npos);
    CHECK(testing::read_file(file) == before);
    // Wersja tuż nad kodem też jest odrzucona (literał: przy nowej migracji podnieść).
    REQUIRE(latest_version(server_migrations()) == 31);
    {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "PRAGMA application_id = 1163087409"));
        REQUIRE(exec_ok(*db, "PRAGMA user_version = 32"));
    }
    CHECK(code_of(open_and_migrate(file)) == DbErrc::schema_too_new);
}

TEST_CASE("Migracje krawedzie: plik tylko do odczytu to blad bez zmiany pliku", "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto file = dir.file("ro.sqlite");
    {
        auto db = Database::open(file);
        REQUIRE(db.has_value());
        REQUIRE(exec_ok(*db, "CREATE TABLE t(x)"));
    }
    const WritableOnExit restore{file};
    fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove);
    const std::string before = testing::read_file(file);
    const auto r = open_and_migrate(file);
    REQUIRE_FALSE(r.has_value());
    CHECK(testing::read_file(file) == before);
}

TEST_CASE("Migracje krawedzie: sciezka z polskimi znakami i spacjami", "[fast][migrations][edge]") {
    const testing::TempDir dir;
    const auto sub = dir.path() / std::filesystem::path(u8"zażółć gęślą jaźń");
    fs::create_directories(sub);
    const auto file = sub / std::filesystem::path(u8"serwer ąę.sqlite");
    {
        auto db = open_and_migrate(file);
        INFO((db ? std::string() : db.error().message));
        REQUIRE(db.has_value());
    }
    CHECK(fs::exists(file));
    auto again = open_and_migrate(file);
    REQUIRE(again.has_value());
    CHECK(version_of(*again) == latest_version(server_migrations()));
}

// -------------------------------------------------------------------------------- klucze obce, CASCADE
namespace {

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

// {tabela -> multizbior (cel, akcja ON DELETE)} z docs/db/server-schema.md: każda strzałka `→ tabela` w
// definicji tabeli to klucz obcy, `ON DELETE CASCADE|SET NULL` ustawia akcję, brak = NO ACTION.
std::map<std::string, std::multiset<std::string>> documented_foreign_keys() {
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
    static const std::regex arrow(R"(\xE2\x86\x92\s*([a-z_0-9]+)(\s+ON DELETE (CASCADE|SET NULL))?)");
    std::map<std::string, std::multiset<std::string>> out;
    for (const std::string& entry : entries) {
        const std::string table = entry.substr(0, entry.find('('));
        for (auto it = std::sregex_iterator(entry.begin(), entry.end(), arrow); it != std::sregex_iterator();
             ++it) {
            const std::string action = (*it)[3].matched ? (*it)[3].str() : "NO ACTION";
            out[table].insert((*it)[1].str() + " " + action);
        }
    }
    return out;
}

std::map<std::string, std::multiset<std::string>> actual_foreign_keys(Database& db) {
    std::map<std::string, std::multiset<std::string>> out;
    auto tables =
        db.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'");
    REQUIRE(tables.has_value());
    std::vector<std::string> names;
    while (*tables->step()) {
        names.push_back(tables->column_text(0));
    }
    for (const std::string& name : names) {
        auto fks = db.prepare(R"(SELECT "table", on_delete FROM pragma_foreign_key_list(?1) WHERE seq = 0)");
        REQUIRE(fks.has_value());
        REQUIRE(fks->bind_text(1, name));
        while (*fks->step()) {
            out[name].insert(fks->column_text(0) + " " + fks->column_text(1));
        }
    }
    return out;
}

Database migrated_memory() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

}  // namespace

TEST_CASE("Schemat krawedzie: klucze obce i ich akcje ON DELETE dokladnie jak w docs/db/server-schema.md",
          "[fast][schema][edge]") {
    Database db = migrated_memory();
    const auto documented = documented_foreign_keys();
    const auto actual = actual_foreign_keys(db);
    REQUIRE(documented.size() > 20);
    std::set<std::string> tables;
    for (const auto& [t, v] : documented) {
        tables.insert(t);
    }
    for (const auto& [t, v] : actual) {
        tables.insert(t);
    }
    for (const std::string& table : tables) {
        INFO("tabela " << table);
        const auto d = documented.find(table);
        const auto a = actual.find(table);
        const std::multiset<std::string> doc_set =
            d == documented.end() ? std::multiset<std::string>{} : d->second;
        const std::multiset<std::string> db_set =
            a == actual.end() ? std::multiset<std::string>{} : a->second;
        std::string doc_text;
        for (const auto& s : doc_set) {
            doc_text += "[" + s + "] ";
        }
        std::string db_text;
        for (const auto& s : db_set) {
            db_text += "[" + s + "] ";
        }
        INFO("dokument: " << doc_text << " baza: " << db_text);
        CHECK(doc_set == db_set);
    }
}

TEST_CASE("Schemat krawedzie: usuniecie konta kaskadowo czysci wszystkie tabele zalezne od konta",
          "[fast][schema][edge]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(2, 'bbb', 'h', 'user', 0)"));
    REQUIRE(exec_ok(db, "INSERT INTO games(id, source, rev) VALUES(1, 'gog', 1)"));
    REQUIRE(exec_ok(
        db,
        "INSERT INTO enroll_codes(code_hash, user_id, created_by, created_at, expires_at) "
        "VALUES(x'0101010101010101010101010101010101010101010101010101010101010101', 1, 'cli', 0, 0)"));
    REQUIRE(exec_ok(
        db,
        "INSERT INTO enroll_pending(user_id, poll_hash, zone, created_at, expires_at, device_name) VALUES(1, "
        "x'0202020202020202020202020202020202020202020202020202020202020202', 'private', 0, 0, 'tv')"));
    REQUIRE(exec_ok(
        db,
        "INSERT INTO art_choice(user_id, target, kind, animated, ref) VALUES(1, 'gog:1', 'logo', 0, '')"));
    REQUIRE(exec_ok(
        db,
        "INSERT INTO art_choice(user_id, target, kind, animated, ref) VALUES(0, 'gog:1', 'logo', 0, '')"));
    REQUIRE(exec_ok(db, "INSERT INTO user_prefs(user_id) VALUES(1)"));
    REQUIRE(exec_ok(db, "INSERT INTO user_steam_games(user_id, game_id) VALUES(1, 1)"));
    REQUIRE(exec_ok(db, "INSERT INTO user_prefs(user_id) VALUES(2)"));

    REQUIRE(exec_ok(db, "DELETE FROM users WHERE id = 1"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM enroll_codes") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM enroll_pending") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM art_choice") == 1);  // wspólny wybór zostaje
    CHECK(scalar(db, "SELECT COUNT(*) FROM user_prefs WHERE user_id = 1") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM user_steam_games") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM user_prefs WHERE user_id = 2") == 1);  // cudze dane nietkniete
    CHECK(scalar(db, "SELECT COUNT(*) FROM games") == 1);                         // gra nie jest kasowana
}

TEST_CASE("Schemat krawedzie: usuniecie urzadzenia kaskadowo czysci tokeny, sesje i media urzadzenia",
          "[fast][schema][edge]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(10, 1, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(
        db, "INSERT INTO devices(id, user_id, state, created_at, name) VALUES(11, 1, 'active', 0, 'tv')"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0101010101010101010101010101010101010101010101010101010101010101', 10, 0)"));
    REQUIRE(exec_ok(db,
                    "INSERT INTO access_tokens(token_hash, device_id, expires_at) "
                    "VALUES(x'0202020202020202020202020202020202020202020202020202020202020202', 11, 0)"));
    REQUIRE(exec_ok(db, "INSERT INTO play_sessions(device_id, client_session_id) VALUES(10, 1)"));
    REQUIRE(exec_ok(
        db, "INSERT INTO device_media(device_id, game_id, kind, source) VALUES(10, 1, 'cover', 'server')"));
    REQUIRE(exec_ok(db, "DELETE FROM devices WHERE id = 10"));
    CHECK(scalar(db, "SELECT COUNT(*) FROM access_tokens") == 1);
    CHECK(scalar(db, "SELECT COUNT(*) FROM play_sessions") == 0);
    CHECK(scalar(db, "SELECT COUNT(*) FROM device_media") == 0);
}

TEST_CASE("Schemat krawedzie: klucz obcy bez ON DELETE blokuje usuniecie rodzica", "[fast][schema][edge]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    REQUIRE(exec_ok(db, "INSERT INTO games(id, source, rev) VALUES(1, 'gog', 1)"));
    REQUIRE(exec_ok(db, "INSERT INTO user_steam_games(user_id, game_id) VALUES(1, 1)"));
    // `game_id → games` bez ON DELETE: NO ACTION, czyli odmowa (gry usuwa się miękko: deleted = 1).
    CHECK(exec_code(db, "DELETE FROM games WHERE id = 1") == DbErrc::constraint);
    CHECK(scalar(db, "SELECT COUNT(*) FROM games") == 1);
    CHECK(scalar(db, "SELECT COUNT(*) FROM user_steam_games") == 1);
}

TEST_CASE("Schemat krawedzie: CHECK dziala takze przy UPDATE, nie tylko INSERT", "[fast][schema][edge]") {
    Database db = migrated_memory();
    REQUIRE(exec_ok(
        db, "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', 'user', 0)"));
    CHECK(exec_code(db, "UPDATE users SET role = 'root' WHERE id = 1") == DbErrc::constraint);
    CHECK(exec_code(db, "UPDATE users SET role = NULL WHERE id = 1") == DbErrc::constraint);
    CHECK(scalar(db, "SELECT COUNT(*) FROM users WHERE role = 'user'") == 1);
    // Spacja, wielkosc liter i dopisek po poprawnej nazwie nie przechodza.
    for (const char* bad : {"user ", " user", "User", "user\\0", "user'"}) {
        auto stmt = db.prepare("UPDATE users SET role = ?1 WHERE id = 1");
        REQUIRE(stmt.has_value());
        REQUIRE(stmt->bind_text(1, bad));
        const auto r = stmt->step();
        INFO(bad);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == DbErrc::constraint);
    }
}

TEST_CASE("Schemat krawedzie: wartosc enumu przekazana parametrem tez jest sprawdzana przez CHECK",
          "[fast][schema][edge][sql]") {
    Database db = migrated_memory();
    auto ins = db.prepare("INSERT INTO users(login, pw_hash, role, created_at) VALUES(?1, 'h', ?2, 0)");
    REQUIRE(ins.has_value());
    REQUIRE(ins->bind_text(1, "x"));
    REQUIRE(ins->bind_text(2, "admin' OR '1'='1"));
    const auto r = ins->step();
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == DbErrc::constraint);
    // Typ blob zamiast tekstu: CHECK porownuje wartosci roznych typow jako rozne.
    REQUIRE(ins->reset().has_value());
    REQUIRE(ins->bind_text(1, "x"));
    REQUIRE(ins->bind_int(2, 0));
    CHECK_FALSE(ins->step().has_value());
}

// ---------------------------------------------------------------------------- opakowanie: wartosci
TEST_CASE("SQLite krawedzie: wartosci graniczne int64 i tekst z NUL wracaja bez zmian",
          "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(n INTEGER, s TEXT, b BLOB)"));
    auto ins = db->prepare("INSERT INTO t VALUES(?1, ?2, ?3)");
    REQUIRE(ins.has_value());
    const std::string with_nul("a\0b\0", 4);
    const std::array<std::int64_t, 6> numbers{std::numeric_limits<std::int64_t>::min(),
                                              std::numeric_limits<std::int64_t>::max(),
                                              9007199254740991,
                                              9007199254740992,
                                              9007199254740993,
                                              -1};
    for (const std::int64_t n : numbers) {
        REQUIRE(ins->bind_int(1, n));
        REQUIRE(ins->bind_text(2, with_nul));
        REQUIRE(ins->bind_blob(3, std::as_bytes(std::span(with_nul))));
        REQUIRE(ins->step().has_value());
        REQUIRE(ins->reset().has_value());
    }
    auto sel = db->prepare("SELECT n, s, b, length(s), length(b) FROM t ORDER BY rowid");
    REQUIRE(sel.has_value());
    for (const std::int64_t n : numbers) {
        REQUIRE(*sel->step());
        CHECK(sel->column_int(0) == n);  // 2^53+1 nie traci dokladnosci (INTEGER, nie double)
        CHECK(sel->column_text(1) == with_nul);
        CHECK(sel->column_blob(2).size() == 4);
    }
}

TEST_CASE("SQLite krawedzie: duzy tekst i blob (1 MiB) przechodza w obie strony", "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(s TEXT, b BLOB)"));
    const std::string big(1U << 20, 'x');
    auto ins = db->prepare("INSERT INTO t VALUES(?1, ?2)");
    REQUIRE(ins.has_value());
    REQUIRE(ins->bind_text(1, big));
    REQUIRE(ins->bind_blob(2, std::as_bytes(std::span(big))));
    REQUIRE(ins->step().has_value());
    auto sel = db->prepare("SELECT s, b FROM t");
    REQUIRE(sel.has_value());
    REQUIRE(*sel->step());
    CHECK(sel->column_text(0) == big);
    CHECK(sel->column_blob(1).size() == big.size());
}

TEST_CASE("SQLite krawedzie: bledy wiazania na zlym indeksie dla kazdego typu", "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    auto stmt = db->prepare("SELECT ?1");
    REQUIRE(stmt.has_value());
    for (const int index : {0, -1, 2, 1000}) {
        INFO("indeks " << index);
        CHECK(code_of(stmt->bind_int(index, 1)) == DbErrc::misuse);
        CHECK(code_of(stmt->bind_text(index, "x")) == DbErrc::misuse);
        CHECK(code_of(stmt->bind_blob(index, {})) == DbErrc::misuse);
        CHECK(code_of(stmt->bind_null(index)) == DbErrc::misuse);
    }
}

TEST_CASE("SQLite krawedzie: komunikat bledu nie zawiera wartosci parametru", "[fast][sqlite][edge][sql]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(login TEXT UNIQUE, k TEXT CHECK(k IN ('a','b')))"));
    auto ins = db->prepare("INSERT INTO t(login, k) VALUES(?1, ?2)");
    REQUIRE(ins.has_value());
    // Kanarek: sztuczna wartość, nie sekret (sprawdzamy, że nie trafia do komunikatu błędu).
    const std::string kanarek = "Tajne-Kanarek-7731";  // skipcq: SCT-A000
    REQUIRE(ins->bind_text(1, kanarek));
    REQUIRE(ins->bind_text(2, "a"));
    REQUIRE(ins->step().has_value());
    REQUIRE(ins->reset().has_value());
    REQUIRE(ins->bind_text(1, kanarek));
    REQUIRE(ins->bind_text(2, "a"));
    const auto dup = ins->step();
    REQUIRE_FALSE(dup.has_value());
    CHECK(dup.error().message.find(kanarek) == std::string::npos);
    REQUIRE(ins->reset().has_value());
    REQUIRE(ins->bind_text(1, "inny"));
    REQUIRE(ins->bind_text(2, kanarek));
    const auto check = ins->step();
    REQUIRE_FALSE(check.has_value());
    CHECK(check.error().message.find(kanarek) == std::string::npos);
}

// ------------------------------------------------------------------------ opakowanie: zapytania, tx
TEST_CASE("SQLite krawedzie: pusty literal i sam komentarz to misuse, nie sukces", "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    CHECK(code_of(db->prepare("")) == DbErrc::misuse);
    CHECK(code_of(db->prepare("   ")) == DbErrc::misuse);
    CHECK(code_of(db->prepare("-- nic")) == DbErrc::misuse);
    CHECK(code_of(db->prepare("/* nic */")) == DbErrc::misuse);
    CHECK_FALSE(db->execute("").has_value());
}

TEST_CASE("SQLite krawedzie: druga instrukcja w literale nie jest po cichu pomijana",
          "[fast][sqlite][edge][sql]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    // Dwie instrukcje: bez kontroli ogona `sqlite3_prepare_v2` wykonalby tylko pierwsza, a druga zniknelaby.
    const auto two = db->execute("CREATE TABLE a(x); CREATE TABLE b(y)");
    CHECK_FALSE(two.has_value());
    CHECK_FALSE(table_exists(*db, "b"));
    CHECK(code_of(db->prepare("SELECT 1; SELECT 2")) == DbErrc::misuse);
    // Jedna instrukcja ze srednikiem, spacjami i komentarzem na koncu jest w porzadku.
    CHECK(db->prepare("SELECT 1;").has_value());
    CHECK(db->prepare("SELECT 1; ").has_value());
    CHECK(db->prepare("SELECT 1; -- koniec").has_value());
    CHECK(db->prepare("SELECT 1 /* x */ ;").has_value());
}

TEST_CASE("SQLite krawedzie: zagniezdzone begin() to blad, a pierwsza transakcja dalej sie wycofuje",
          "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(v INTEGER)"));
    {
        auto outer = db->begin();
        REQUIRE(outer.has_value());
        REQUIRE(exec_ok(*db, "INSERT INTO t VALUES(1)"));
        const auto inner = db->begin();
        REQUIRE_FALSE(inner.has_value());
        // Nieudana wewnetrzna transakcja nie moze wycofac ani zatwierdzic zewnetrznej.
        CHECK(scalar(*db, "SELECT COUNT(*) FROM t") == 1);
    }  // ROLLBACK zewnetrznej
    CHECK(scalar(*db, "SELECT COUNT(*) FROM t") == 0);
}

TEST_CASE(
    "SQLite krawedzie: po commit kolejna transakcja jest mozliwa, a przeniesiona nie wycofuje podwojnie",
    "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(v INTEGER)"));
    auto first = db->begin();
    REQUIRE(first.has_value());
    REQUIRE(exec_ok(*db, "INSERT INTO t VALUES(1)"));
    Transaction moved(std::move(*first));
    REQUIRE(moved.commit().has_value());
    {
        auto second = db->begin();
        REQUIRE(second.has_value());
        REQUIRE(exec_ok(*db, "INSERT INTO t VALUES(2)"));
    }  // wycofane
    CHECK(scalar(*db, "SELECT COUNT(*) FROM t") == 1);
}

TEST_CASE("SQLite krawedzie: constraint w srodku transakcji nie zatwierdza czesciowych zmian po wyjsciu",
          "[fast][sqlite][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "CREATE TABLE t(v INTEGER UNIQUE)"));
    {
        auto tx = db->begin();
        REQUIRE(tx.has_value());
        REQUIRE(exec_ok(*db, "INSERT INTO t VALUES(1)"));
        CHECK(exec_code(*db, "INSERT INTO t VALUES(1)") == DbErrc::constraint);
        // Kontynuacja po błędzie bez commit: wszystko wraca przy zniszczeniu.
    }
    CHECK(scalar(*db, "SELECT COUNT(*) FROM t") == 0);
}

TEST_CASE("Migracje krawedzie: migrate() odrzuca wersje o jeden wyzsza niz kod, a rowna kodowi przyjmuje",
          "[fast][migrations][edge]") {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(exec_ok(*db, "PRAGMA application_id = 1163087409"));
    REQUIRE(latest_version(server_migrations()) == 31);  // literał niżej = najnowsza + 1
    REQUIRE(exec_ok(*db, "PRAGMA user_version = 32"));
    CHECK(code_of(migrate(*db, server_migrations())) == DbErrc::schema_too_new);
    CHECK(version_of(*db) == 32);
    auto same = Database::open_memory();
    REQUIRE(same.has_value());
    REQUIRE(migrate(*same, server_migrations()).has_value());
    CHECK(migrate(*same, server_migrations()).has_value());  // wersja == kod: nic do zrobienia
}
