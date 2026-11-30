#include "es/srv/infra/sqlite.hpp"

#include <sqlite3.h>

#include <limits>
#include <utility>

namespace es::srv::infra {

namespace {

DbErrc classify(int rc) noexcept {
    switch (rc & 0xFF) {
        case SQLITE_CONSTRAINT:
            return DbErrc::constraint;
        case SQLITE_BUSY:
        case SQLITE_LOCKED:
            return DbErrc::busy;
        case SQLITE_MISUSE:
        case SQLITE_RANGE:
            return DbErrc::misuse;
        case SQLITE_CANTOPEN:
        case SQLITE_NOTADB:
            return DbErrc::open_failed;
        default:
            return DbErrc::sql_error;
    }
}

// Komunikat z SQLite zawiera tekst błędu, ale nie wartości parametrów.
DbError make_error(sqlite3* db, int rc) {
    return DbError{classify(rc), rc, db != nullptr ? sqlite3_errmsg(db) : sqlite3_errstr(rc)};
}

std::unexpected<DbError> unexpected_error(sqlite3* db, int rc) {
    return std::unexpected<DbError>(make_error(db, rc));
}

std::string utf8_name(const std::filesystem::path& file) {
    const std::u8string u8 = file.u8string();
    return std::string(u8.begin(), u8.end());
}

constexpr int kBusyTimeoutMs = 5000;

// Nazwy, które SQLite traktuje specjalnie: pusta (baza tymczasowa), `:memory:` i URI `file:` (parametry w
// nazwie zmieniają tryb, np. `?mode=memory` albo `?vfs=`). Plik bazy serwera to zawsze zwykła ścieżka.
std::optional<DbError> special_name_error(const std::string& name) {
    if (name.empty() || name == ":memory:" || name.starts_with("file:")) {
        return DbError{DbErrc::open_failed, 0,
                       "niedozwolona nazwa pliku bazy (pusta, :memory: albo URI file:)"};
    }
    return std::nullopt;
}

#ifdef SQLITE_OPEN_NOFOLLOW
constexpr int kNoFollow = SQLITE_OPEN_NOFOLLOW;  // odmowa otwarcia przez dowiązanie symboliczne
#else
constexpr int kNoFollow = 0;
#endif

}  // namespace

std::string_view to_string(DbErrc code) noexcept {
    switch (code) {
        case DbErrc::open_failed:
            return "open_failed";
        case DbErrc::sql_error:
            return "sql_error";
        case DbErrc::constraint:
            return "constraint";
        case DbErrc::busy:
            return "busy";
        case DbErrc::misuse:
            return "misuse";
        case DbErrc::schema_too_new:
            return "schema_too_new";
        case DbErrc::bad_migrations:
            return "bad_migrations";
        case DbErrc::migration_failed:
            return "migration_failed";
        case DbErrc::pragma_failed:
            return "pragma_failed";
        case DbErrc::foreign_database:
            return "foreign_database";
    }
    return {};
}

// ------------------------------------------------------------------------------------------------ Statement
Statement::Statement(Statement&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), stmt_(std::exchange(other.stmt_, nullptr)) {}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        sqlite3_finalize(stmt_);
        db_ = std::exchange(other.db_, nullptr);
        stmt_ = std::exchange(other.stmt_, nullptr);
    }
    return *this;
}

Statement::~Statement() {
    sqlite3_finalize(stmt_);
}

DbResult<void> Statement::check(int rc) const noexcept {
    if (rc == SQLITE_OK || rc == SQLITE_ROW || rc == SQLITE_DONE) {
        return {};
    }
    return unexpected_error(db_, rc);
}

DbResult<void> Statement::bind_int(int index, std::int64_t value) noexcept {
    return check(sqlite3_bind_int64(stmt_, index, value));
}

DbResult<void> Statement::bind_text(int index, std::string_view value) noexcept {
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::unexpected(DbError{DbErrc::misuse, SQLITE_TOOBIG, "tekst za duży"});
    }
    return check(sqlite3_bind_text(stmt_, index, value.data(), static_cast<int>(value.size()),
                                   SQLITE_TRANSIENT));  // NOLINT(performance-no-int-to-ptr)
}

DbResult<void> Statement::bind_blob(int index, std::span<const std::byte> value) noexcept {
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::unexpected(DbError{DbErrc::misuse, SQLITE_TOOBIG, "blob za duży"});
    }
    // Pusty blob: sqlite3_bind_blob z nullptr wiąże NULL, więc podajemy zawsze niezerowy wskaźnik.
    static constexpr std::byte kEmpty{};
    const void* data =
        value.empty() ? static_cast<const void*>(&kEmpty) : static_cast<const void*>(value.data());
    return check(sqlite3_bind_blob(stmt_, index, data, static_cast<int>(value.size()),
                                   SQLITE_TRANSIENT));  // NOLINT(performance-no-int-to-ptr)
}

DbResult<void> Statement::bind_null(int index) noexcept {
    return check(sqlite3_bind_null(stmt_, index));
}

DbResult<bool> Statement::step() noexcept {
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc == SQLITE_DONE) {
        return false;
    }
    return unexpected_error(db_, rc);
}

DbResult<void> Statement::reset() noexcept {
    // sqlite3_reset zwraca kod ostatniego `step`; błąd z `step` został już zgłoszony, więc tu go nie
    // powtarzamy.
    sqlite3_reset(stmt_);
    return check(sqlite3_clear_bindings(stmt_));
}

int Statement::column_count() const noexcept {
    return sqlite3_column_count(stmt_);
}

bool Statement::column_is_null(int column) const noexcept {
    return sqlite3_column_type(stmt_, column) == SQLITE_NULL;
}

std::int64_t Statement::column_int(int column) const noexcept {
    return sqlite3_column_int64(stmt_, column);
}

std::string Statement::column_text(int column) const {
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
    const int bytes = sqlite3_column_bytes(stmt_, column);
    return text == nullptr ? std::string() : std::string(text, static_cast<std::size_t>(bytes));
}

std::vector<std::byte> Statement::column_blob(int column) const {
    const void* data = sqlite3_column_blob(stmt_, column);
    const int bytes = sqlite3_column_bytes(stmt_, column);
    if (data == nullptr || bytes <= 0) {
        return {};
    }
    const auto* first = static_cast<const std::byte*>(data);
    return std::vector<std::byte>(first, first + bytes);
}

// ------------------------------------------------------------------------------------------------
// Transaction
Transaction::Transaction(Transaction&& other) noexcept : db_(std::exchange(other.db_, nullptr)) {}

Transaction::~Transaction() {
    if (db_ != nullptr) {
        sqlite3_exec(db_->db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
}

DbResult<void> Transaction::commit() noexcept {
    if (db_ == nullptr) {
        return std::unexpected(DbError{DbErrc::misuse, SQLITE_MISUSE, "transakcja już zakończona"});
    }
    Database* db = std::exchange(db_, nullptr);
    char* message = nullptr;
    const int rc = sqlite3_exec(db->db_, "COMMIT", nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        DbError error{classify(rc), rc, message != nullptr ? message : sqlite3_errstr(rc)};
        sqlite3_free(message);
        sqlite3_exec(db->db_, "ROLLBACK", nullptr, nullptr, nullptr);
        return std::unexpected(std::move(error));
    }
    return {};
}

// ------------------------------------------------------------------------------------------------ Database
Database::Database(Database&& other) noexcept : db_(std::exchange(other.db_, nullptr)) {}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        sqlite3_close_v2(db_);
        db_ = std::exchange(other.db_, nullptr);
    }
    return *this;
}

Database::~Database() {
    sqlite3_close_v2(db_);
}

DbResult<Database> Database::open_with_flags(const std::string& utf8_name, int flags) {
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(utf8_name.c_str(), &raw, flags, nullptr);
    if (rc != SQLITE_OK) {
        DbError error{DbErrc::open_failed, rc, raw != nullptr ? sqlite3_errmsg(raw) : sqlite3_errstr(rc)};
        sqlite3_close_v2(raw);
        return std::unexpected(std::move(error));
    }
    Database db(raw);
    sqlite3_busy_timeout(raw, kBusyTimeoutMs);
    if (auto fk = db.execute("PRAGMA foreign_keys = ON"); !fk) {
        return std::unexpected(std::move(fk.error()));
    }
    // PRAGMA nie zgłasza błędu, gdy nie zadziała (np. wewnątrz transakcji albo w kompilacji bez kluczy
    // obcych).
    auto fk_state = db.query_text("PRAGMA foreign_keys");
    if (!fk_state) {
        return std::unexpected(std::move(fk_state.error()));
    }
    if (!fk_state->has_value() || **fk_state != "1") {
        return std::unexpected(DbError{DbErrc::pragma_failed, 0, "nie udało się włączyć foreign_keys"});
    }
    return db;
}

DbResult<Database> Database::open(const std::filesystem::path& file) {
    const std::string name = utf8_name(file);
    if (auto bad = special_name_error(name)) {
        return std::unexpected(std::move(*bad));
    }
    return open_with_flags(name,
                           SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX | kNoFollow);
}

DbResult<Database> Database::open_read_only(const std::filesystem::path& file) {
    const std::string name = utf8_name(file);
    if (auto bad = special_name_error(name)) {
        return std::unexpected(std::move(*bad));
    }
    return open_with_flags(name, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX | kNoFollow);
}

DbResult<Database> Database::open_memory() {
    return open_with_flags(":memory:", SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX);
}

DbResult<Statement> Database::prepare(Sql sql) noexcept {
    sqlite3_stmt* stmt = nullptr;
    const std::string_view text = sql.view();
    const char* tail = nullptr;
    const int rc = sqlite3_prepare_v2(db_, text.data(), static_cast<int>(text.size()), &stmt, &tail);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return unexpected_error(db_, rc);
    }
    if (stmt == nullptr) {  // pusty tekst albo sam komentarz
        return std::unexpected(DbError{DbErrc::misuse, SQLITE_MISUSE, "puste zapytanie"});
    }
    // `sqlite3_prepare_v2` kompiluje tylko pierwszą instrukcję: druga nie może zniknąć po cichu.
    const char* const end = text.data() + text.size();
    if (tail != nullptr && tail < end) {
        sqlite3_stmt* rest = nullptr;
        const int rest_rc = sqlite3_prepare_v2(db_, tail, static_cast<int>(end - tail), &rest, nullptr);
        const bool extra_statement = rest_rc != SQLITE_OK || rest != nullptr;
        sqlite3_finalize(rest);
        if (extra_statement) {
            sqlite3_finalize(stmt);
            return std::unexpected(
                DbError{DbErrc::misuse, SQLITE_MISUSE, "wiele instrukcji w jednym zapytaniu"});
        }
    }
    return Statement(db_, stmt);
}

DbResult<void> Database::execute(Sql sql) noexcept {
    auto stmt = prepare(sql);
    if (!stmt) {
        return std::unexpected(std::move(stmt.error()));
    }
    for (;;) {
        auto row = stmt->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return {};
        }
    }
}

DbResult<Transaction> Database::begin() noexcept {
    char* message = nullptr;
    const int rc = sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        DbError error{classify(rc), rc, message != nullptr ? message : sqlite3_errstr(rc)};
        sqlite3_free(message);
        return std::unexpected(std::move(error));
    }
    return Transaction(this);
}

DbResult<std::int64_t> Database::user_version() noexcept {
    auto stmt = prepare("PRAGMA user_version");
    if (!stmt) {
        return std::unexpected(std::move(stmt.error()));
    }
    auto row = stmt->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    return *row ? stmt->column_int(0) : 0;
}

DbResult<std::optional<std::string>> Database::query_text(Sql sql) noexcept {
    auto stmt = prepare(sql);
    if (!stmt) {
        return std::unexpected(std::move(stmt.error()));
    }
    auto row = stmt->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>(stmt->column_text(0));
}

std::int64_t Database::last_insert_rowid() const noexcept {
    return sqlite3_last_insert_rowid(db_);
}

int Database::changes() const noexcept {
    return sqlite3_changes(db_);
}

DbResult<void> Database::exec_script(std::string_view script) noexcept {
    const std::string text(script);  // sqlite3_exec wymaga napisu zakończonego zerem
    char* message = nullptr;
    const int rc = sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        DbError error{classify(rc), rc, message != nullptr ? message : sqlite3_errstr(rc)};
        sqlite3_free(message);
        return std::unexpected(std::move(error));
    }
    return {};
}

}  // namespace es::srv::infra
