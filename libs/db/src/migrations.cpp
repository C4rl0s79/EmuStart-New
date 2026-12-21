#include "es/db/migrations.hpp"

#include "es/common/error_text.hpp"

#include <array>
#include <charconv>
#include <system_error>
#include <utility>

namespace es::db {

// Jedyne miejsce wykonujące skrypty wielu instrukcji (`Database::exec_script`); lint `lint.sql_concat`
// pilnuje, że nie wywołuje się go z innych plików.
class DdlAccess {
public:
    static DbResult<void> run(Database& db, std::string_view script) noexcept {
        return db.exec_script(script);
    }
};

namespace {

DbError fail_with(DbErrc code, std::string message) {
    return DbError{code, 0, std::move(message)};
}

DbResult<std::int64_t> int_pragma(Database& db, Sql sql) {
    auto text = db.query_text(sql);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    if (!text->has_value()) {
        return std::unexpected(fail_with(DbErrc::sql_error, "brak wyniku odczytu ustawienia bazy"));
    }
    std::int64_t value = 0;
    const std::string& s = **text;
    const char* const end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, value);
    const bool whole = ec == std::errc{} && ptr == end;
    if (!whole) {
        return std::unexpected(fail_with(DbErrc::sql_error, "odczyt ustawienia bazy nie dał liczby"));
    }
    return value;
}

// Czy plik należy do serwera EmuStart: wersja nieujemna; przy wersji > 0 nasz `application_id`; przy wersji 0
// pusty `sqlite_master` i `application_id` 0 albo nasz. Inaczej odmowa bez żadnej zmiany w pliku.
DbResult<std::int64_t> check_identity(Database& db, std::int64_t application_id) {
    auto version = int_pragma(db, "PRAGMA user_version");
    if (!version) {
        return std::unexpected(std::move(version.error()));
    }
    auto app_id = int_pragma(db, "PRAGMA application_id");
    if (!app_id) {
        return std::unexpected(std::move(app_id.error()));
    }
    auto objects = int_pragma(db, "SELECT count(*) FROM sqlite_master");
    if (!objects) {
        return std::unexpected(std::move(objects.error()));
    }
    if (*version < 0) {
        return std::unexpected(
            fail_with(DbErrc::foreign_database, "ujemna wersja schematu: to nie jest baza serwera"));
    }
    if (*version > 0 && *app_id != application_id) {
        return std::unexpected(
            fail_with(DbErrc::foreign_database,
                      "plik ma inny application_id: to nie jest baza tego programu EmuStart"));
    }
    if (*version == 0 && (*objects != 0 || (*app_id != 0 && *app_id != application_id))) {
        return std::unexpected(fail_with(
            DbErrc::foreign_database, "plik bez wersji schematu zawiera już dane: to nie jest baza serwera"));
    }
    return *version;
}

std::string describe(const Migration& m) {
    std::string out = "migracja ";
    out += std::to_string(m.version);
    out += " (";
    out += m.name;
    out += ")";
    return out;
}

DbResult<void> validate(std::span<const Migration> migrations) {
    int expected = 1;
    for (const Migration& m : migrations) {
        if (m.version != expected || m.script == nullptr) {
            return std::unexpected(fail_with(
                DbErrc::bad_migrations, "lista migracji musi być ciągiem 1..N ze skryptami; problem przy " +
                                            std::to_string(m.version)));
        }
        ++expected;
    }
    return {};
}

DbResult<void> apply_one(Database& db, const Migration& m, std::int64_t application_id) {
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    // Wersja czytana ponownie pod blokadą zapisu: inny proces mógł migrować między odczytem a BEGIN
    // IMMEDIATE.
    auto locked_version = db.user_version();
    if (!locked_version) {
        return std::unexpected(std::move(locked_version.error()));
    }
    if (*locked_version >= m.version) {
        return {};  // już zastosowana; ~Transaction: ROLLBACK bez zmian
    }
    if (*locked_version != m.version - 1) {
        return std::unexpected(
            fail_with(DbErrc::migration_failed, describe(m) + ": wersja bazy zmieniła się w trakcie"));
    }
    // `m.script()` buduje tekst z literałów i nazw enumów; nie przyjmuje danych z zewnątrz.
    if (auto ran = DdlAccess::run(db, m.script()); !ran) {
        DbError error = std::move(ran.error());
        error.message = describe(m) + ": " + error.message;
        error.code = DbErrc::migration_failed;
        return std::unexpected(std::move(error));  // ~Transaction: ROLLBACK
    }
    // `user_version` jest zapisywany w tej samej transakcji; PRAGMA nie przyjmuje parametrów, a numer to int
    // z kodu.
    const std::string set_version =  // sql-lint-allow: numer migracji z kodu, bez danych zewnętrznych
        "PRAGMA user_version = " + std::to_string(m.version);
    if (auto ran = DdlAccess::run(db, set_version); !ran) {
        DbError error = std::move(ran.error());
        error.message = describe(m) + ": " + error.message;
        error.code = DbErrc::migration_failed;
        return std::unexpected(std::move(error));
    }
    if (m.version == 1) {
        // Znak rozpoznawczy pliku (np. „ESN1” serwera); PRAGMA nie przyjmuje parametrów.
        const std::string set_app_id =  // sql-lint-allow: stała programu z kodu, bez danych zewnętrznych
            "PRAGMA application_id = " + std::to_string(application_id);
        if (auto marked = DdlAccess::run(db, set_app_id); !marked) {
            DbError error = std::move(marked.error());
            error.message = describe(m) + ": " + error.message;
            error.code = DbErrc::migration_failed;
            return std::unexpected(std::move(error));
        }
    }
    if (auto committed = tx->commit(); !committed) {
        DbError error = std::move(committed.error());
        error.message = describe(m) + ": " + error.message;
        error.code = DbErrc::migration_failed;
        return std::unexpected(std::move(error));
    }
    return {};
}

std::string too_new_message(std::int64_t found, int supported) {
    return "baza ma wersję schematu " + std::to_string(found) + ", a ten serwer obsługuje najwyżej " +
           std::to_string(supported) + " (uruchom nowszą wersję serwera)";
}

}  // namespace

int latest_version(std::span<const Migration> migrations) noexcept {
    return migrations.empty() ? 0 : migrations.back().version;
}

DbResult<int> migrate(Database& db, std::span<const Migration> migrations, std::int64_t application_id) {
    if (auto valid = validate(migrations); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    const int latest = latest_version(migrations);
    auto current = check_identity(db, application_id);
    if (!current) {
        return std::unexpected(std::move(current.error()));
    }
    if (*current > latest) {
        return std::unexpected(fail_with(DbErrc::schema_too_new, too_new_message(*current, latest)));
    }
    for (const Migration& m : migrations) {
        if (m.version <= *current) {
            continue;
        }
        if (auto applied = apply_one(db, m, application_id); !applied) {
            return std::unexpected(std::move(applied.error()));
        }
    }
    return latest;
}

DbResult<std::optional<std::int64_t>> read_file_version(const std::filesystem::path& file,
                                                        std::int64_t application_id) {
    std::error_code ec;
    const bool present = std::filesystem::exists(file, ec);
    if (ec) {
        // Nie wiemy, czy plik jest: bez kontroli tożsamości nie wolno go otworzyć do zapisu (WAL zmienia
        // plik).
        return std::unexpected(
            fail_with(DbErrc::open_failed, "nie da się sprawdzić pliku bazy: " + es::common::error_text(ec)));
    }
    if (!present) {
        return std::optional<std::int64_t>{};
    }
    auto ro = Database::open_read_only(file);
    if (!ro) {
        return std::unexpected(std::move(ro.error()));
    }
    auto version = check_identity(*ro, application_id);
    if (!version) {
        return std::unexpected(std::move(version.error()));
    }
    return std::optional<std::int64_t>(*version);
}

DbResult<Database> open_and_migrate(const std::filesystem::path& file, std::span<const Migration> migrations,
                                    std::int64_t application_id) {
    if (auto valid = validate(migrations); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    // Tożsamość i wersję czytamy na połączeniu tylko do odczytu, zanim ustawimy tryb WAL (to już zmiana
    // pliku): obcy plik albo nowsza baza zostają nietknięte.
    auto existing = read_file_version(file, application_id);
    if (!existing) {
        return std::unexpected(std::move(existing.error()));
    }
    const int latest = latest_version(migrations);
    if (existing->has_value() && **existing > latest) {
        return std::unexpected(fail_with(DbErrc::schema_too_new, too_new_message(**existing, latest)));
    }

    auto db = Database::open(file);
    if (!db) {
        return std::unexpected(std::move(db.error()));
    }
    auto mode = db->query_text("PRAGMA journal_mode = WAL");
    if (!mode) {
        return std::unexpected(std::move(mode.error()));
    }
    if (!mode->has_value() || **mode != "wal") {
        return std::unexpected(fail_with(DbErrc::pragma_failed, "nie udało się włączyć journal_mode=WAL"));
    }
    if (auto sync = db->execute("PRAGMA synchronous = NORMAL"); !sync) {
        return std::unexpected(std::move(sync.error()));
    }
    // Pamięć podręczna stron 64 MiB (domyślnie ~2 MiB; 5d-14): wstawianie rekordów chunków do dużych tabel
    // nie czyta stron z macierzy HDD zajętej zapisem chunków (pomiar 2026-12-21: ~14 ms na rekord). To limit,
    // nie przydział — pamięć rośnie tylko z użyciem.
    if (auto cache = db->execute("PRAGMA cache_size = -65536"); !cache) {
        return std::unexpected(std::move(cache.error()));
    }
    if (auto migrated = migrate(*db, migrations, application_id); !migrated) {
        return std::unexpected(std::move(migrated.error()));
    }
    return db;
}

}  // namespace es::db
