#include "es/cli/infra/accounts.hpp"

#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <span>
#include <system_error>
#include <tuple>
#include <utility>

namespace es::cli::infra {

namespace fs = std::filesystem;

namespace {

// Ustawienia urządzenia; każde inne należy do gracza.
#define ES_ACCOUNT_KEYS                                                                                    \
    "key NOT IN ('accounts.active', 'accounts.remove', 'updates.check_interval', 'updates.apply_policy', " \
    "'dir.games', "                                                                                        \
    "'dir.roms', 'pads.order') AND key NOT LIKE 'offline_game:%' AND key NOT LIKE 'gogsaves.%' "           \
    "AND key NOT LIKE 'pin.guard:%'"

// Tabele gracza. Wspólne zostają: gry, emulatory i zadania, `runtime_bindings` (co jest na dysku),
// `art_image` (plik obrazka) oraz `save_sync` i `save_slot`, które mają konto w kluczu.
#define ES_ACCOUNT_TABLES(X) \
    X(images)                \
    X(art_choice)            \
    X(art_search)            \
    X(art_match)             \
    X(series)                \
    X(series_search) X(releases) X(collections) X(library) X(meta) X(play_sessions) X(setting_pending)

#define ES_PARK(t) \
    db::Sql("DELETE FROM konto." #t), db::Sql("INSERT INTO konto." #t " SELECT * FROM main." #t),
#define ES_LOAD(t) db::Sql("INSERT INTO main." #t " SELECT * FROM konto." #t),
#define ES_CLEAR(t) db::Sql("DELETE FROM main." #t),

constexpr db::Sql kPark[] = {
    ES_ACCOUNT_TABLES(ES_PARK) db::Sql("DELETE FROM konto.settings"),
    db::Sql("INSERT INTO konto.settings SELECT * FROM main.settings WHERE " ES_ACCOUNT_KEYS)};
constexpr db::Sql kClear[] = {ES_ACCOUNT_TABLES(ES_CLEAR)
                                  db::Sql("DELETE FROM main.settings WHERE " ES_ACCOUNT_KEYS)};
constexpr db::Sql kLoad[] = {ES_ACCOUNT_TABLES(ES_LOAD) db::Sql(
    "INSERT INTO main.settings SELECT * FROM konto.settings WHERE " ES_ACCOUNT_KEYS)};
constexpr db::Sql kSeed[] = {
    db::Sql(
        "INSERT INTO main.art_choice(target, kind, animated, manual, provider, ref, pending) "
        "SELECT target, kind, animated, manual, provider, ref, 2 FROM konto.art_choice WHERE manual >= 0"),
    db::Sql("INSERT INTO main.art_search SELECT * FROM konto.art_search"),
    db::Sql("INSERT INTO main.art_match SELECT * FROM konto.art_match"),
    db::Sql("INSERT INTO main.settings SELECT * FROM konto.settings WHERE key LIKE 'look.%' OR key IN "
            "('profile', 'tv.logo_size', 'deck.enabled', 'deck.layout', 'library.sort', 'library.show')")};

#undef ES_PARK
#undef ES_LOAD
#undef ES_CLEAR

db::DbResult<void> run(db::Database& db, std::span<const db::Sql> statements) {
    for (const db::Sql& sql : statements) {
        if (auto r = db.execute(sql); !r) {
            return r;
        }
    }
    return {};
}

db::DbResult<void> run(db::DbResult<db::Statement> s, std::int64_t id) {
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_int(1, id); !b) {
        return b;
    }
    if (auto r = s->step(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return {};
}

std::unexpected<db::DbError> refuse(std::string why) {
    return std::unexpected(db::DbError{db::DbErrc::misuse, 0, std::move(why)});
}

// Baza innego gracza widoczna jako `konto` do końca zakresu.
class Attached {
public:
    explicit Attached(db::Database& db) : db_(&db) {}
    Attached(const Attached&) = delete;
    Attached& operator=(const Attached&) = delete;
    ~Attached() { [[maybe_unused]] const auto r = db_->execute("DETACH DATABASE konto"); }

private:
    db::Database* db_;
};

// Jawna lista nie zawiera ustawień, tokenów urządzenia ani danych dostawców poza identyfikatorami.
constexpr db::Sql kSnapshot[] = {
    db::Sql("CREATE TABLE snapshot.scope(version INTEGER, server TEXT, user_id TEXT)"),
    db::Sql("CREATE TABLE snapshot.images AS SELECT * FROM main.images"),
    db::Sql("CREATE TABLE snapshot.art_choice AS SELECT * FROM main.art_choice"),
    db::Sql("CREATE TABLE snapshot.art_search AS SELECT * FROM main.art_search"),
    db::Sql("CREATE TABLE snapshot.art_match AS SELECT * FROM main.art_match"),
    db::Sql("CREATE TABLE snapshot.art_image AS SELECT * FROM main.art_image")};
constexpr db::Sql kRestore[] = {
    db::Sql("INSERT OR IGNORE INTO main.images SELECT * FROM snapshot.images"),
    db::Sql("INSERT OR IGNORE INTO main.art_choice SELECT * FROM snapshot.art_choice"),
    db::Sql("INSERT OR IGNORE INTO main.art_search SELECT * FROM snapshot.art_search"),
    db::Sql("INSERT OR IGNORE INTO main.art_match SELECT * FROM snapshot.art_match"),
    db::Sql("INSERT OR IGNORE INTO main.art_image SELECT * FROM snapshot.art_image")};

db::DbResult<void> art_copy(db::Database& db, const fs::path& file, const std::string& server,
                            const std::string& user, bool save) {
    {
        auto attach = db.prepare("ATTACH DATABASE ?1 AS snapshot");
        if (!attach || !attach->bind_text(1, common::utf8_of(file)) || !attach->step()) {
            return refuse("nie można otworzyć kopii grafik");
        }
    }
    struct Detach {
        db::Database& db;
        ~Detach() { std::ignore = db.execute("DETACH DATABASE snapshot"); }
    } detach{db};
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (save) {
        if (auto r = run(db, kSnapshot); !r) {
            return r;
        }
        auto scope = db.prepare("INSERT INTO snapshot.scope VALUES(2, ?1, ?2)");
        if (!scope || !scope->bind_text(1, server) || !scope->bind_text(2, user) || !scope->step()) {
            return refuse("nie można zapisać właściciela kopii grafik");
        }
    }
    auto check = db.query_text("PRAGMA snapshot.quick_check");
    if (!check || *check != "ok") {
        return refuse("uszkodzona kopia grafik");
    }
    if (!save) {
        {
            auto owner =
                db.prepare("SELECT 1 FROM snapshot.scope WHERE version=2 AND server=?1 AND user_id=?2");
            if (!owner || !owner->bind_text(1, server) || !owner->bind_text(2, user) ||
                !owner->step().value_or(false)) {
                return refuse("niezgodny właściciel lub wersja kopii grafik");
            }
        }
        if (auto r = run(db, kRestore); !r) {
            return r;
        }
        if (auto r = db.execute("INSERT OR REPLACE INTO meta VALUES('art_restored','1')"); !r) {
            return r;
        }
    }
    return tx->commit();
}

}  // namespace

db::DbResult<void> backup_art(db::Database& db, const fs::path& folder, const std::string& server,
                              const std::string& user) {
    if (server.empty() || user.empty()) {
        return refuse("niepotwierdzony właściciel kopii grafik");
    }
    const auto temp = folder / "art-index.tmp";
    const auto current = folder / "art-index.sqlite";
    const auto previous = folder / "art-index.previous";
    std::error_code ec;
    fs::remove(temp, ec);
    if (ec) {
        return refuse("nie można przygotować kopii grafik");
    }
    if (auto r = art_copy(db, temp, server, user, true); !r) {
        return r;
    }
    if (fs::exists(current, ec)) {
        fs::rename(current, previous, ec);
    }
    if (!ec) {
        fs::rename(temp, current, ec);
    }
    if (ec) {
        return refuse("nie można zatwierdzić kopii grafik");
    }
    return {};
}

db::DbResult<void> restore_art(db::Database& db, const fs::path& folder, const std::string& server,
                               const std::string& user) {
    if (server.empty() || user.empty()) {
        return refuse("niepotwierdzony właściciel kopii grafik");
    }
    // Tylko utracona baza. Cofnięty wybór albo usunięty obraz nie może wrócić z poprzedniej generacji.
    const auto known = db.query_text(
        "SELECT 1 WHERE EXISTS(SELECT 1 FROM meta WHERE key IN ('art_rev','art_restored')) "
        "OR EXISTS(SELECT 1 FROM art_choice) OR EXISTS(SELECT 1 FROM images) "
        "OR EXISTS(SELECT 1 FROM art_search) OR EXISTS(SELECT 1 FROM art_match)");
    if (!known) {
        return std::unexpected(known.error());
    }
    if (*known) {
        return {};
    }
    db::DbResult<void> result;
    for (const auto* name : {"art-index.sqlite", "art-index.previous"}) {
        const auto file = folder / name;
        std::error_code ec;
        if (fs::is_regular_file(file, ec)) {
            result = art_copy(db, file, server, user, false);
            if (result) {
                break;
            }
        } else if (ec && ec != std::errc::no_such_file_or_directory) {
            return refuse("brak dostępu do kopii grafik");
        }
    }
    return result;
}

db::DbResult<std::optional<fs::path>> copy_choices(db::Database& db, const fs::path& folder) {
    // Bez numerów przerwane pobieranie całości zaczyna się od nowa: kopia sprzed niego już jest.
    const auto known = db.query_text(
        "SELECT 1 FROM meta WHERE key IN ('library_rev', 'art_rev', 'series_rev', 'collections_rev') LIMIT "
        "1");
    if (!known) {
        return std::unexpected(known.error());
    }
    if (!*known) {
        return std::nullopt;
    }
    const fs::path file =
        folder / std::format("wybory-{:%Y%m%d-%H%M%S}.sqlite",
                             std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
    const fs::path temp = folder / "wybory.tmp";
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (!ec) {
        fs::remove(temp, ec);
    }
    if (ec) {
        return refuse("nie można przygotować kopii wyborów gracza");
    }
    {
        auto attach = db.prepare("ATTACH DATABASE ?1 AS snapshot");
        if (!attach || !attach->bind_text(1, common::utf8_of(temp)) || !attach->step()) {
            return refuse("nie można utworzyć kopii wyborów gracza");
        }
    }
    struct Detach {
        db::Database& db;
        ~Detach() { std::ignore = db.execute("DETACH DATABASE snapshot"); }
    };
    {
        const Detach detach{db};
        auto tx = db.begin();
        if (!tx) {
            return std::unexpected(std::move(tx.error()));
        }
        // Tytuł obok klucza gry, żeby kopię dało się przeczytać bez biblioteki.
        constexpr db::Sql kCopy[] = {
            db::Sql("CREATE TABLE snapshot.collections AS SELECT c.*, l.title FROM main.collections c "
                    "LEFT JOIN main.library l ON l.game_id = c.game"),
            db::Sql("CREATE TABLE snapshot.series AS SELECT s.*, l.title FROM main.series s "
                    "LEFT JOIN main.library l ON l.game_id = s.target WHERE s.manual <> 0"),
            db::Sql("CREATE TABLE snapshot.art_choice AS SELECT a.*, l.title FROM main.art_choice a "
                    "LEFT JOIN main.library l ON l.game_id = a.target WHERE a.manual = 1"),
            db::Sql("CREATE TABLE snapshot.settings AS SELECT * FROM main.settings WHERE key LIKE "
                    "'library.%' OR key LIKE 'look.%' OR key IN ('deck.layout', 'achievements.hardcore', "
                    "'xenia.full_version')")};
        if (auto r = run(db, kCopy); !r) {
            return std::unexpected(std::move(r.error()));
        }
        if (auto r = tx->commit(); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    fs::rename(temp, file, ec);
    if (ec) {
        return refuse("nie można zatwierdzić kopii wyborów gracza");
    }
    return file;
}

fs::path AccountStore::folder(std::int64_t id) const {
    return id == 1 ? data_ : data_ / "konta" / std::to_string(id);
}

db::DbResult<std::vector<Account>> AccountStore::list() {
    auto s = db_->prepare("SELECT id, name FROM accounts ORDER BY id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::vector<Account> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_int(0), s->column_text(1)});
    }
}

db::DbResult<std::int64_t> AccountStore::active() {
    auto s = db_->prepare(
        "SELECT id FROM accounts ORDER BY id = (SELECT CAST(value AS INTEGER) FROM settings WHERE key = "
        "'accounts.active') DESC, id LIMIT 1");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    return *row ? s->column_int(0) : 1;
}

db::DbResult<void> AccountStore::attach(std::int64_t id) {
    std::error_code ec;
    fs::create_directories(folder(id), ec);
    const fs::path file = folder(id) / "konto.sqlite";
    if (auto parked = open_client_db(file); !parked) {  // tworzy albo podnosi schemat
        return std::unexpected(std::move(parked.error()));
    }
    auto s = db_->prepare("ATTACH DATABASE ?1 AS konto");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_text(1, common::utf8_of(file)); !b) {
        return b;
    }
    if (auto r = s->step(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return {};
}

db::DbResult<void> AccountStore::park(std::int64_t id) {
    if (auto r = attach(id); !r) {
        return r;
    }
    const Attached attached(*db_);
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    if (auto r = run(*db_, kPark); !r) {
        return r;
    }
    return tx->commit();
}

db::DbResult<void> AccountStore::set_active(std::int64_t id) {
    return run(db_->prepare(
                   "INSERT OR REPLACE INTO settings(key, value) VALUES('accounts.active', CAST(?1 AS TEXT))"),
               id);
}

db::DbResult<void> AccountStore::activate(std::int64_t id) {
    const auto now = active();
    const auto all = list();
    if (!now || !all) {
        return std::unexpected(!now ? now.error() : all.error());
    }
    if (*now == id) {
        return {};
    }
    if (std::ranges::find(*all, id, &Account::id) == all->end()) {
        return refuse("nie ma takiego gracza");
    }
    if (auto r = park(*now); !r) {
        return r;
    }
    if (auto r = attach(id); !r) {
        return r;
    }
    const Attached attached(*db_);
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    for (const std::span<const db::Sql> step :
         {std::span<const db::Sql>(kClear), std::span<const db::Sql>(kLoad)}) {
        if (auto r = run(*db_, step); !r) {
            return r;
        }
    }
    if (auto r = set_active(id); !r) {
        return r;
    }
    return tx->commit();
}

db::DbResult<std::int64_t> AccountStore::create() {
    const auto now = active();
    const auto all = list();
    if (!now || !all) {
        return std::unexpected(!now ? now.error() : all.error());
    }
    if (all->empty()) {
        return refuse("brak pierwszego gracza");
    }
    // Folder, którego nie dało się usunąć, ma w sobie urządzenie i klucze poprzedniego gracza: ten numer
    // odpada.
    std::int64_t id = all->back().id + 1;
    std::error_code ec;
    for (fs::remove_all(folder(id), ec); fs::exists(folder(id), ec); fs::remove_all(folder(id), ec)) {
        ++id;
    }
    fs::create_directories(folder(id), ec);
    if (ec) {
        return refuse("nie da się utworzyć folderu gracza");
    }
    if (auto r = park(*now); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = attach(all->front().id); !r) {
        return std::unexpected(std::move(r.error()));
    }
    const Attached attached(*db_);
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    for (const std::span<const db::Sql> step :
         {std::span<const db::Sql>(kClear), std::span<const db::Sql>(kSeed)}) {
        if (auto r = run(*db_, step); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    if (auto r = run(db_->prepare("INSERT INTO accounts(id, name) VALUES(?1, '')"), id); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = set_active(id); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = tx->commit(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return id;
}

db::DbResult<void> AccountStore::rename(const std::string& name) {
    const auto now = active();
    if (!now) {
        return std::unexpected(now.error());
    }
    auto s = db_->prepare("UPDATE accounts SET name = ?2 WHERE id = ?1");
    if (s) {
        if (auto b = s->bind_text(2, name); !b) {
            return b;
        }
    }
    return run(std::move(s), *now);
}

db::DbResult<void> AccountStore::remove(std::int64_t id) {
    const auto now = active();
    const auto all = list();
    if (!now || !all) {
        return std::unexpected(!now ? now.error() : all.error());
    }
    const auto other = std::ranges::find_if(*all, [&](const Account& a) { return a.id != id; });
    if (other == all->end()) {
        return refuse("to jedyny gracz na tym komputerze");
    }
    if (*now == id) {
        if (auto r = activate(other->id); !r) {
            return r;
        }
    }
    if (auto r = run(db_->prepare("DELETE FROM accounts WHERE id = ?1"), id); !r) {
        return r;
    }
    std::error_code ec;
    if (id != 1) {
        fs::remove_all(folder(id), ec);
        return {};
    }
    // Folder pierwszego gracza jest folderem danych programu: tylko pliki gracza.
    for (const char* name :
         {"device.bin", "keys.bin", "konto.sqlite", "konto.sqlite-wal", "konto.sqlite-shm"}) {
        fs::remove(data_ / name, ec);
    }
    return {};
}

db::DbResult<void> AccountStore::remove_later(std::int64_t id) {
    return run(db_->prepare(
                   "INSERT OR REPLACE INTO settings(key, value) VALUES('accounts.remove', CAST(?1 AS TEXT))"),
               id);
}

db::DbResult<void> AccountStore::prune() {
    auto all = list();
    const auto marked = db_->query_text("SELECT value FROM settings WHERE key = 'accounts.remove'");
    if (!all || !marked) {
        return std::unexpected(!all ? all.error() : marked.error());
    }
    if (*marked) {
        const auto gone =
            std::ranges::find_if(*all, [&](const Account& a) { return std::to_string(a.id) == **marked; });
        if (gone != all->end()) {
            if (all->size() == 1) {  // jedyny, który zapomniał PIN-u: zaczyna od nowa
                if (auto r = create(); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
            if (auto r = remove(gone->id); !r) {
                return r;
            }
        }
        if (auto r = db_->execute("DELETE FROM settings WHERE key = 'accounts.remove'"); !r) {
            return r;
        }
        all = list();
    }
    if (!all) {
        return std::unexpected(all.error());
    }
    std::size_t left = all->size();
    for (const Account& a : *all) {
        std::error_code ec;
        const bool registered = fs::exists(folder(a.id) / "device.bin", ec);
        if (left > 1 && !ec && !registered && a.name.empty()) {
            if (auto r = remove(a.id); !r) {
                return r;
            }
            --left;
        }
    }
    return {};
}

}  // namespace es::cli::infra
