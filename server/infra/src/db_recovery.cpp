#include "es/srv/infra/db_recovery.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <windows.h>

#include <chrono>
#include <format>
#include <iostream>
#include <system_error>
#include <utility>

namespace es::srv::infra {

namespace {

namespace fs = std::filesystem;

fs::path with(const fs::path& file, const wchar_t* suffix) {
    return file.native() + suffix;
}

fs::path unpacked(const fs::path& db_file) {
    return with(db_file, L".kopia.tmp");
}
// Pod tą nazwą kopia jest już sprawdzona i zatwierdzona przez użytkownika.
fs::path approved(const fs::path& db_file) {
    return with(db_file, L".przywracana");
}

bool is_damage(const DbError& e) {
    constexpr int kCorrupt = 11;  // SQLITE_CORRUPT
    constexpr int kNotADatabase = 26;
    const int code = e.sqlite_code & 0xFF;  // bez rozszerzenia
    return code == kCorrupt || code == kNotADatabase;
}

DbResult<bool> run(Database& db, Sql sql, std::int64_t value) {
    auto s = db.prepare(sql);
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_int(1, value); !b) {
        return std::unexpected(std::move(b.error()));
    }
    return s->step();
}

// Numery zmian w kopii są niższe od tych, które klienci już widzieli: następne zmiany dostałyby numery uznane
// za znane. Przesunięcie o zegar (ms, jak w `save_versions`) jest większe niż liczba zmian utraconych od
// kopii, więc klient dostaje wszystko od nowa, a bibliotekę jako pełną migawkę (`library.min_rev`).
DbResult<void> renumber(Database& db, std::int64_t now_ms) {
    struct Stream {
        Sql exists;
        Sql shift;
    };
    const Stream streams[] = {
        {"SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'change_log'",
         "UPDATE change_log SET rev = rev + ?1"},
        {"SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'art_choice'",
         "UPDATE art_choice SET rev = rev + ?1"},
        {"SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'game_series'",
         "UPDATE game_series SET rev = rev + ?1"},
        {"SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'user_collections'",
         "UPDATE user_collections SET rev = rev + ?1"}};
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    for (const Stream& s : streams) {
        const auto known = db.query_text(s.exists);
        if (!known) {
            return std::unexpected(known.error());
        }
        if (!*known) {
            continue;  // kopia sprzed tej tabeli
        }
        if (auto r = run(db, s.shift, now_ms); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    // Pusta tabela nie ma jeszcze licznika, a po kopii mogła już coś zawierać.
    if (auto r = db.execute(
            "INSERT INTO sqlite_sequence(name, seq) SELECT name, 0 FROM sqlite_master WHERE type = 'table' "
            "AND "
            "name IN ('change_log', 'art_choice', 'game_series', 'user_collections') AND name NOT IN "
            "(SELECT name FROM sqlite_sequence)");
        !r) {
        return r;
    }
    if (auto r = run(db,
                     "UPDATE sqlite_sequence SET seq = seq + ?1 WHERE name IN "
                     "('change_log', 'art_choice', 'game_series', 'user_collections')",
                     now_ms);
        !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = run(db,
                     "INSERT OR REPLACE INTO settings(key, value) SELECT 'library.min_rev', "
                     "CAST(COALESCE(MAX(rev), ?1) AS TEXT) FROM change_log",
                     now_ms);
        !r) {
        return std::unexpected(std::move(r.error()));
    }
    // Odłożona baza może wskazywać pliki, których kopia nie zna: usuwanie dopiero po zgodzie, od nowej listy.
    if (auto r = db.execute("INSERT OR REPLACE INTO settings(key, value) VALUES('gc.held', '1')"); !r) {
        return r;
    }
    if (auto r = db.execute("DELETE FROM job_checkpoints WHERE key = 'gc'"); !r) {
        return r;
    }
    return tx->commit();
}

std::expected<std::optional<std::string>, std::string> outcome(const DbError& e) {
    if (is_damage(e)) {
        return std::optional(e.message);
    }
    return std::unexpected(e.message);
}

}  // namespace

std::expected<RunMarker, std::string> RunMarker::acquire(const fs::path& data_dir) {
    const fs::path file = data_dir / "serwer-pracuje";
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD code = GetLastError();
    if (h == INVALID_HANDLE_VALUE) {
        return std::unexpected(
            code == ERROR_SHARING_VIOLATION
                ? "serwer już działa na tych samych danych (" + common::utf8_of(data_dir) + ")"
                : "nie można zapisać w " + common::utf8_of(data_dir) + ": " +
                      common::error_text(std::error_code(static_cast<int>(code), std::system_category())));
    }
    FlushFileBuffers(h);
    return RunMarker(h, code == ERROR_ALREADY_EXISTS);
}

RunMarker::RunMarker(RunMarker&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)), unclean_(other.unclean_), data_ok_(other.data_ok_) {}

RunMarker::~RunMarker() {
    if (handle_ == nullptr) {
        return;
    }
    if (data_ok_) {
        FILE_DISPOSITION_INFO gone{TRUE};
        SetFileInformationByHandle(handle_, FileDispositionInfo, &gone, sizeof(gone));
    }
    CloseHandle(handle_);
}

bool flush_file(const fs::path& file) noexcept {
    HANDLE h =
        CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    const BOOL ok = FlushFileBuffers(h);
    CloseHandle(h);
    return ok != FALSE;
}

std::expected<std::optional<std::string>, std::string> database_damage(const fs::path& db_file, bool full) {
    if (!full) {
        const auto version = read_file_version(db_file);
        // Inne powody (nowsza albo obca baza) zgłasza zwykłe otwarcie.
        return version || !is_damage(version.error()) ? std::optional<std::string>{}
                                                      : std::optional(version.error().message);
    }
    auto db = Database::open(db_file);  // dołącza też dziennik WAL z chwili wyłączenia
    if (!db) {
        return outcome(db.error());
    }
    const auto check = db->query_text("PRAGMA quick_check(1)");
    if (!check) {
        return outcome(check.error());
    }
    const std::string text = check->value_or("brak wyniku sprawdzenia");
    return text == "ok" ? std::optional<std::string>{} : std::optional(text);
}

bool newer_than_program(const fs::path& db_file) {
    const auto version = read_file_version(db_file);
    return version && *version && **version > latest_version(server_migrations());
}

std::optional<std::string> stage_backup(const fs::path& backup_dir, const fs::path& db_file) {
    const fs::path out = unpacked(db_file);
    for (std::string& name : list_backups(backup_dir)) {
        drop_staged_backup(db_file);  // także dziennik po przerwanym przywracaniu
        auto done = extract_database(backup_dir / common::path_of(name), out);
        if (done && !flush_file(out)) {
            done = std::unexpected(std::string("zapis na dysk nie powiódł się"));
        }
        if (done) {
            auto copy = Database::open_read_only(out);
            const auto check =
                copy ? copy->query_text("PRAGMA quick_check(1)") : std::unexpected(copy.error());
            const bool sound = check && check->value_or("") == "ok";
            if (sound && !newer_than_program(out)) {
                return std::move(name);
            }
            done = std::unexpected(
                std::string(sound ? "zrobiła ją nowsza wersja serwera" : "baza w kopii jest uszkodzona"));
        }
        std::cerr << "es-server: kopia " << name << " pominięta: " << done.error() << '\n';
    }
    drop_staged_backup(db_file);
    return std::nullopt;
}

void drop_staged_backup(const fs::path& db_file) noexcept {
    for (const wchar_t* suffix : {L"-wal", L"-shm", L""}) {
        DeleteFileW(with(unpacked(db_file), suffix).c_str());
    }
}

std::expected<void, std::string> restore_staged_backup(const fs::path& db_file) {
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch());
    {
        auto copy = Database::open(unpacked(db_file));
        const auto done = copy ? renumber(*copy, now.count()) : std::unexpected(copy.error());
        if (!done) {
            return std::unexpected("przywracanie kopii: " + done.error().message);
        }
    }
    std::error_code ec;
    if (fs::exists(with(unpacked(db_file), L"-wal"), ec) || ec || !flush_file(unpacked(db_file))) {
        return std::unexpected("przywracanie kopii: zapis na dysk nie powiódł się");
    }
    fs::rename(unpacked(db_file), approved(db_file), ec);
    if (ec) {
        return std::unexpected("przywracanie kopii: " + common::error_text(ec));
    }
    return finish_restore(db_file);
}

std::expected<void, std::string> finish_restore(const fs::path& db_file) {
    std::error_code ec;
    if (!fs::exists(approved(db_file), ec)) {
        return {};
    }
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const fs::path aside = with(db_file, std::format(L".uszkodzona-{:%Y%m%d-%H%M%S}Z", now).c_str());
    // Dziennik najpierw: zostawiony przy przywróconej bazie zostałby do niej dopisany.
    for (const wchar_t* suffix : {L"-wal", L"-shm", L""}) {
        const fs::path from = with(db_file, suffix);
        if (fs::exists(from, ec)) {
            fs::rename(from, with(aside, suffix), ec);
        }
        if (ec) {
            return std::unexpected("przywracanie kopii: " + common::utf8_of(from) + ": " +
                                   common::error_text(ec));
        }
    }
    fs::rename(approved(db_file), db_file, ec);
    if (ec) {
        return std::unexpected("przywracanie kopii: " + common::error_text(ec));
    }
    std::cerr << "es-server: baza przywrócona z kopii, poprzednia zostaje jako "
              << common::utf8_of(aside.filename()) << '\n';
    return {};
}

}  // namespace es::srv::infra
