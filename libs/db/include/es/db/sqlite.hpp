#pragma once

// Cienkie opakowanie SQLite wspólne dla serwera i klienta (es_db). Zasady (THREAT-MODEL R3-17):
//  - zapytania wyłącznie przygotowane z parametrami: `Database::prepare` i `execute` przyjmują `Sql`, a ten
//    typ da się zbudować tylko z literału napisowego w czasie kompilacji (`consteval`). Łańcuch zbudowany
//    w czasie działania (konkatenacja, `std::format`, dane użytkownika) nie skompiluje się jako zapytanie;
//    wartości przekazuje się przez `Statement::bind_*`;
//  - skrypty DDL wielu instrukcji (migracje) idą wyłącznie przez `DdlAccess` z libs/db/src/migrations.cpp;
//  - klucze obce włączone przy każdym otwarciu, `busy_timeout` 5 s;
//  - wszystkie błędy zwracane jako `DbError` (bez wyjątków); wartości parametrów nie trafiają do komunikatów.
//
// Połączenie jest jednowątkowe (jeden zapisujący, docs/db/server-schema.md, docs/db/client-schema.md).
// `Statement` nie może przeżyć `Database`.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

struct sqlite3;       // NOLINT: typ C z sqlite3.h
struct sqlite3_stmt;  // NOLINT: typ C z sqlite3.h

namespace es::db {

enum class DbErrc {
    open_failed,       // nie da się otworzyć pliku bazy
    sql_error,         // błąd składni, brak tabeli itp.
    constraint,        // naruszenie UNIQUE / NOT NULL / CHECK / FOREIGN KEY
    busy,              // baza zajęta przez innego zapisującego (po busy_timeout)
    misuse,            // zły indeks parametru, kolumny itp.
    schema_too_new,    // `user_version` bazy > najnowsza migracja w kodzie
    bad_migrations,    // lista migracji nie jest ciągiem 1..N
    migration_failed,  // migracja wycofana
    pragma_failed,     // nie udało się ustawić trybu (np. WAL) albo `foreign_keys`
    foreign_database,  // plik nie jest bazą tego programu EmuStart (obcy `application_id`, ujemna wersja,
                       // tabele bez wersji)
};

[[nodiscard]] std::string_view to_string(DbErrc code) noexcept;

struct DbError {
    DbErrc code = DbErrc::sql_error;
    int sqlite_code = 0;  // wynik sqlite3 (rozszerzony), 0 gdy błąd nie pochodzi z SQLite
    std::string message;
};

template <class T>
using DbResult = std::expected<T, DbError>;

// Zapytanie jako literał. Gwarancja: konstruktor jest `consteval` i w czasie stałym czyta każdy znak tablicy,
// więc przyjmuje wyłącznie tablicę znaków, której zawartość jest stałą czasu kompilacji: literał napisowy
// albo tablicę `constexpr`. Niestała tablica (`static char buf[]`), `std::string`, `std::string_view` i
// `const char*` nie kompilują się (sprawdza to test CTest `infra.compile.sql_static_array` z kontrolą
// pozytywną `infra.compile.sql_literal_ok`; `std::string`, `std::string_view` i `const char*` dodatkowo
// `static_assert` niżej). Nie chroni to przed `constexpr` tablicą zbudowaną z danych stałych; dane z czasu
// działania nie mają jak się tam znaleźć.
class Sql {
public:
    template <std::size_t N>
    consteval Sql(const char (&literal)[N]) noexcept  // NOLINT(google-explicit-constructor): celowo niejawny
        : text_(literal, N - 1) {
        static_assert(N >= 1, "literał musi mieć znak końca");
        // Odczyt zawartości wymusza stałość: odczyt niestałej tablicy nie jest wyrażeniem stałym.
        for (std::size_t i = 0; i + 1 < N; ++i) {
            if (literal[i] == '\0') {
                throw "Sql: literał z osadzonym NUL";
            }
        }
        if (literal[N - 1] != '\0') {
            throw "Sql: brak znaku końca";
        }
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept { return text_; }

private:
    std::string_view text_;
};

class Database;

class Statement {
public:
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    ~Statement();

    // Parametry numerowane od 1 (`?1`, `?2`, ...). Tekst musi być UTF-8.
    [[nodiscard]] DbResult<void> bind_int(int index, std::int64_t value) noexcept;
    [[nodiscard]] DbResult<void> bind_text(int index, std::string_view value) noexcept;
    [[nodiscard]] DbResult<void> bind_blob(int index, std::span<const std::byte> value) noexcept;
    [[nodiscard]] DbResult<void> bind_null(int index) noexcept;

    // true = jest wiersz, false = koniec.
    [[nodiscard]] DbResult<bool> step() noexcept;
    // Wraca na początek i czyści parametry.
    [[nodiscard]] DbResult<void> reset() noexcept;

    [[nodiscard]] int column_count() const noexcept;
    [[nodiscard]] bool column_is_null(int column) const noexcept;
    [[nodiscard]] std::int64_t column_int(int column) const noexcept;
    [[nodiscard]] std::string column_text(int column) const;
    [[nodiscard]] std::vector<std::byte> column_blob(int column) const;

private:
    friend class Database;
    Statement(sqlite3* db, sqlite3_stmt* stmt) noexcept : db_(db), stmt_(stmt) {}
    [[nodiscard]] DbResult<void> check(int rc) const noexcept;

    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_ = nullptr;
};

// Transakcja `BEGIN IMMEDIATE`; bez `commit()` destruktor robi ROLLBACK.
class Transaction {
public:
    Transaction(Transaction&& other) noexcept;
    Transaction& operator=(Transaction&&) = delete;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction();

    [[nodiscard]] DbResult<void> commit() noexcept;

private:
    friend class Database;
    explicit Transaction(Database* db) noexcept : db_(db) {}

    Database* db_ = nullptr;  // nullptr po commit/przeniesieniu
};

class DdlAccess;  // migrations.cpp: jedyny wykonawca skryptów wielu instrukcji

class Database {
public:
    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database();

    // Otwiera (tworzy, jeśli brak) plik bazy do odczytu i zapisu. Ustawia `foreign_keys=ON` (i sprawdza, że
    // jest włączone) oraz `busy_timeout`; nie zmienia trybu dziennika ani wersji schematu (to robi
    // `open_and_migrate`). Odrzuca nazwę pustą, `:memory:` i URI `file:`; nie podąża za dowiązaniem
    // symbolicznym, gdy SQLite to umie.
    [[nodiscard]] static DbResult<Database> open(const std::filesystem::path& file);
    // Tylko do odczytu, bez tworzenia pliku i bez zmiany czegokolwiek w nim.
    [[nodiscard]] static DbResult<Database> open_read_only(const std::filesystem::path& file);
    [[nodiscard]] static DbResult<Database> open_memory();

    [[nodiscard]] DbResult<Statement> prepare(Sql sql) noexcept;
    // Instrukcja bez parametrów i bez wyniku (np. `PRAGMA foreign_keys = ON`).
    [[nodiscard]] DbResult<void> execute(Sql sql) noexcept;
    [[nodiscard]] DbResult<Transaction> begin() noexcept;

    [[nodiscard]] DbResult<std::int64_t> user_version() noexcept;
    // Pierwsza kolumna pierwszego wiersza jako tekst (np. `PRAGMA journal_mode`); nullopt dla braku wiersza.
    [[nodiscard]] DbResult<std::optional<std::string>> query_text(Sql sql) noexcept;

    [[nodiscard]] std::int64_t last_insert_rowid() const noexcept;
    [[nodiscard]] int changes() const noexcept;
    // Przerywa trwające zapytanie tego połączenia (kończy się błędem). Wolno wołać z innego wątku.
    void interrupt() noexcept;

private:
    friend class DdlAccess;
    friend class Transaction;
    explicit Database(sqlite3* db) noexcept : db_(db) {}
    [[nodiscard]] static DbResult<Database> open_with_flags(const std::string& utf8_name, int flags);
    [[nodiscard]] DbResult<void> exec_script(std::string_view script) noexcept;

    sqlite3* db_ = nullptr;
};

static_assert(!std::is_convertible_v<std::string, Sql>, "Sql nie może powstać z napisu z czasu działania");
static_assert(!std::is_convertible_v<std::string_view, Sql>, "Sql nie może powstać z string_view");
static_assert(!std::is_convertible_v<const char*, Sql>, "Sql nie może powstać ze wskaźnika");

}  // namespace es::db
