#include "es/cli/infra/client_db.hpp"

#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <array>
#include <cstring>
#include <utility>

namespace es::cli::infra {

namespace {

constexpr std::array<db::Migration, 20> kMigrations{{
    {1, "schemat_klienta", &client_schema_0001_script},
    {2, "klucze_gier", &client_schema_0002_script},
    {3, "grafiki_dostawcow", &client_schema_0003_script},
    {4, "filtry_biblioteki", &client_schema_0004_script},
    {5, "serie_gier", &client_schema_0005_script},
    {6, "kolekcje", &client_schema_0006_script},
    {7, "tytuly z dwiema nazwami", &client_schema_0007_script},
    {8, "zapisy gier", &client_schema_0008_script},
    {9, "slot zapisow", &client_schema_0009_script},
    {10, "ponowne szukanie grafik", &client_schema_0010_script},
    {11, "gra w serwisie grafik", &client_schema_0011_script},
    {12, "logo alfabetem lacinskim", &client_schema_0012_script},
    {13, "wydania jednej gry", &client_schema_0013_script},
    {14, "gracze na komputerze", &client_schema_0014_script},
    {15, "ustawienia gracza do wyslania", &client_schema_0015_script},
    {16, "ponowne szukanie serii", &client_schema_0016_script},
    {17, "producent, regiony i rozmiar gry", &client_schema_0017_script},
    {18, "lokalne grafiki i instalacje ROM", &client_schema_0018_script},
    {19, "opisy gier Steam", &client_schema_0019_script},
    {20, "folder zapisow gracza", &client_schema_0020_script},
}};

template <class T>
db::DbResult<T> fail_db(db::DbError e) {
    return std::unexpected(std::move(e));
}

#define ES_LIBRARY_COLUMNS                                                                    \
    "game_id, source, system_id, title, sort_title, year, rev, flags, genres_json, players, " \
    "developer, regions_json, size"

std::vector<std::string> read_strings(const db::Statement& s, int column) {
    std::vector<std::string> out;
    if (s.column_is_null(column)) {
        return out;
    }
    boost::system::error_code ec;
    const boost::json::value v = boost::json::parse(s.column_text(column), ec);
    if (const auto* list = ec ? nullptr : v.if_array()) {
        for (const boost::json::value& g : *list) {
            if (g.is_string()) {
                out.emplace_back(g.get_string());
            }
        }
    }
    return out;
}

std::string strings_json(const std::vector<std::string>& v) {
    return boost::json::serialize(boost::json::array(v.begin(), v.end()));
}

api::LibraryItem read_item(const db::Statement& s) {
    api::LibraryItem item;
    item.id = s.column_text(0);
    item.source = api::parse<api::GameSource>(s.column_text(1)).value_or(api::GameSource::gog);
    if (!s.column_is_null(2)) {
        item.system_id = s.column_text(2);
    }
    item.title = s.column_text(3);
    item.sort_title = s.column_text(4);
    if (!s.column_is_null(5)) {
        item.year = static_cast<int>(s.column_int(5));
    }
    item.rev = s.column_int(6);
    const auto flags = static_cast<std::uint32_t>(s.column_int(7));
    for (std::size_t i = 0; i < api::enum_count<api::GameFlag>; ++i) {
        if (const auto f = static_cast<api::GameFlag>(i); (flags & api::mask_bit(f)) != 0U) {
            item.flags.push_back(f);
        }
    }
    item.genres = read_strings(s, 8);
    if (!s.column_is_null(9)) {
        item.players = static_cast<int>(s.column_int(9));
    }
    if (!s.column_is_null(10)) {
        item.developer = s.column_text(10);
    }
    item.regions = read_strings(s, 11);
    if (!s.column_is_null(12)) {
        item.size = s.column_int(12);
    }
    return item;
}

}  // namespace

std::span<const db::Migration> client_migrations() noexcept {
    return kMigrations;
}

// Pełny schemat z docs/db/client-schema.md; ścieżki (`rel_*`, `path`) względne wobec <root>.
std::string client_schema_0001_script() {
    return R"sql(
CREATE TABLE server(id INTEGER PRIMARY KEY CHECK(id = 1), server_id TEXT, device_id INTEGER, spki_sha256 BLOB,
  urls_json TEXT);
CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT) WITHOUT ROWID;
CREATE TABLE library(game_id INTEGER PRIMARY KEY, source TEXT NOT NULL, system_id TEXT, title TEXT NOT NULL,
  sort_title TEXT NOT NULL, year INTEGER, cover_sha256 BLOB, flags INTEGER NOT NULL DEFAULT 0, rev INTEGER NOT NULL);
CREATE INDEX library_sort ON library(sort_title);
CREATE INDEX library_system_sort ON library(system_id, sort_title);
CREATE TABLE media_choice(game_id INTEGER, kind TEXT, sha256 BLOB, PRIMARY KEY(game_id, kind)) WITHOUT ROWID;
CREATE TABLE packages_installed(package_id TEXT PRIMARY KEY, kind TEXT, game_id INTEGER, rel_dir TEXT,
  index_sha256 BLOB, install_manifest_sha256 BLOB, selection_json TEXT, state TEXT,
  auto_installed INTEGER DEFAULT 0, installed_at INTEGER, last_checked_at INTEGER) WITHOUT ROWID;
CREATE INDEX packages_installed_game ON packages_installed(game_id);
CREATE INDEX packages_installed_state ON packages_installed(state);
CREATE TABLE installed_units(package_id TEXT REFERENCES packages_installed(package_id) ON DELETE CASCADE,
  unit_key TEXT, manifest_sha256 BLOB, PRIMARY KEY(package_id, unit_key)) WITHOUT ROWID;
CREATE TABLE manifest_blobs(sha256 BLOB PRIMARY KEY, kind TEXT, rel_path TEXT, refcount INTEGER) WITHOUT ROWID;
CREATE TABLE runtime_bindings(game_id INTEGER PRIMARY KEY, variant_id INTEGER, rom_pkg TEXT, emulator_pkg TEXT,
  core_pkg TEXT, bios_pkgs_json TEXT, launch_profile_json TEXT, updated_at INTEGER);
CREATE TABLE runtime_packages(package_id TEXT PRIMARY KEY, kind TEXT, index_sha256 BLOB, size INTEGER,
  systems_json TEXT, state TEXT) WITHOUT ROWID;
CREATE TABLE save_locations(game_id INTEGER, variant_id INTEGER, emu_family TEXT, core TEXT, config_dir TEXT,
  serial TEXT, rom_sha256 BLOB, path TEXT, PRIMARY KEY(game_id, variant_id, emu_family, core)) WITHOUT ROWID;
CREATE TABLE local_files(sha256 BLOB, rel_path TEXT, PRIMARY KEY(sha256, rel_path)) WITHOUT ROWID;
CREATE TABLE jobs(id INTEGER PRIMARY KEY, package_id TEXT, kind TEXT, state TEXT, target_index_sha256 BLOB,
  bytes_total INTEGER, bytes_done INTEGER, error TEXT, created_at INTEGER, updated_at INTEGER);
CREATE INDEX jobs_state ON jobs(state);
CREATE TABLE job_files(job_id INTEGER REFERENCES jobs(id) ON DELETE CASCADE, file_idx INTEGER, path TEXT,
  state TEXT, tmp_name TEXT, chunk_bitmap BLOB, PRIMARY KEY(job_id, file_idx)) WITHOUT ROWID;
CREATE TABLE job_chunks(job_id INTEGER REFERENCES jobs(id) ON DELETE CASCADE, sha256 BLOB, file_idx INTEGER,
  offset INTEGER, PRIMARY KEY(job_id, sha256)) WITHOUT ROWID;
CREATE TABLE update_journal(job_id INTEGER REFERENCES jobs(id), seq INTEGER, op TEXT, path TEXT, state TEXT,
  PRIMARY KEY(job_id, seq)) WITHOUT ROWID;
CREATE TABLE finalize_steps(package_id TEXT, idx INTEGER, kind TEXT, args_json TEXT, undo_json TEXT,
  needs_uac INTEGER, state TEXT, PRIMARY KEY(package_id, idx)) WITHOUT ROWID;
CREATE TABLE play_sessions(id INTEGER PRIMARY KEY, game_id INTEGER, started_at INTEGER, ended_at INTEGER,
  uploaded INTEGER DEFAULT 0);
CREATE INDEX play_sessions_uploaded ON play_sessions(uploaded);
CREATE TABLE steam_installs(appid INTEGER PRIMARY KEY, library_dir TEXT, state TEXT, size INTEGER,
  last_seen INTEGER);
CREATE TABLE images(game_id INTEGER, kind TEXT, sha256 BLOB, variant TEXT, rel_path TEXT, source TEXT,
  thumb_rel TEXT, reported INTEGER DEFAULT 0, fetched_at INTEGER, PRIMARY KEY(game_id, kind)) WITHOUT ROWID;
CREATE INDEX images_reported ON images(reported);
CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT) WITHOUT ROWID;
CREATE TABLE update_schedule(id INTEGER PRIMARY KEY CHECK(id = 1), next_check_at INTEGER, last_result TEXT);
CREATE TABLE client_update(id INTEGER PRIMARY KEY CHECK(id = 1), installed_version TEXT, pending_version TEXT,
  state TEXT, backup_rel TEXT, updated_at INTEGER);
)sql";
}

// 5c-29: gra rozpoznawana kluczem platformy (`gog:<numer>`), nie numerem serwera. Dane pod starymi numerami
// nie dają się przypisać kluczom, więc tabele gier powstają od nowa, a biblioteka przychodzi w pełnej
// migawce. `packages_installed` zostaje (zainstalowane gry; `game_id` nigdy nie był zapisywany).
std::string client_schema_0002_script() {
    return R"sql(
DROP TABLE library;
CREATE TABLE library(game_id TEXT PRIMARY KEY, source TEXT NOT NULL, system_id TEXT, title TEXT NOT NULL,
  sort_title TEXT NOT NULL, year INTEGER, cover_sha256 BLOB, flags INTEGER NOT NULL DEFAULT 0, rev INTEGER NOT NULL)
  WITHOUT ROWID;
CREATE INDEX library_sort ON library(sort_title);
CREATE INDEX library_system_sort ON library(system_id, sort_title);
DELETE FROM meta WHERE key = 'library_rev';
DROP TABLE media_choice;
CREATE TABLE media_choice(game_id TEXT, kind TEXT, sha256 BLOB, PRIMARY KEY(game_id, kind)) WITHOUT ROWID;
DROP TABLE runtime_bindings;
CREATE TABLE runtime_bindings(game_id TEXT PRIMARY KEY, variant_id INTEGER, rom_pkg TEXT, emulator_pkg TEXT,
  core_pkg TEXT, bios_pkgs_json TEXT, launch_profile_json TEXT, updated_at INTEGER) WITHOUT ROWID;
DROP TABLE save_locations;
CREATE TABLE save_locations(game_id TEXT, variant_id INTEGER, emu_family TEXT, core TEXT, config_dir TEXT,
  serial TEXT, rom_sha256 BLOB, path TEXT, PRIMARY KEY(game_id, variant_id, emu_family, core)) WITHOUT ROWID;
DROP TABLE play_sessions;
CREATE TABLE play_sessions(id INTEGER PRIMARY KEY, game_id TEXT, started_at INTEGER, ended_at INTEGER,
  uploaded INTEGER DEFAULT 0);
CREATE INDEX play_sessions_uploaded ON play_sessions(uploaded);
DROP TABLE images;
CREATE TABLE images(game_id TEXT, kind TEXT, sha256 BLOB, variant TEXT, rel_path TEXT, source TEXT,
  thumb_rel TEXT, reported INTEGER DEFAULT 0, fetched_at INTEGER, PRIMARY KEY(game_id, kind)) WITHOUT ROWID;
CREATE INDEX images_reported ON images(reported);
)sql";
}

// 7-5: wybory grafik od dostawców (kopia `/me/art-choices`), pobrane pliki i wyniki wyszukiwania. `retry_at`
// (ms): kiedy wolno spróbować znowu. `media_choice` była pusta: jej trasa nigdy nie powstała.
std::string client_schema_0003_script() {
    return R"sql(
DROP TABLE media_choice;
CREATE TABLE art_choice(target TEXT, kind TEXT, animated INTEGER, manual INTEGER, provider TEXT NOT NULL,
  ref TEXT NOT NULL, pending INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(target, kind, animated, manual)) WITHOUT ROWID;
CREATE INDEX art_choice_pending ON art_choice(pending) WHERE pending = 1;
CREATE TABLE art_image(provider TEXT, ref TEXT, sha256 TEXT, retry_at INTEGER NOT NULL,
  PRIMARY KEY(provider, ref)) WITHOUT ROWID;
CREATE TABLE art_search(target TEXT, provider TEXT, provider_game TEXT, title TEXT NOT NULL,
  retry_at INTEGER NOT NULL, PRIMARY KEY(target, provider)) WITHOUT ROWID;
)sql";
}

// 6b-20: gatunki i liczba graczy do filtrów. Bez `library_rev` klient pobiera całą listę od nowa.
std::string client_schema_0004_script() {
    return R"sql(
ALTER TABLE library ADD COLUMN genres_json TEXT;
ALTER TABLE library ADD COLUMN players INTEGER;
DELETE FROM meta WHERE key = 'library_rev';
)sql";
}

// 7-7c: kopia `/me/series` i gry już sprawdzone. `retry_at` (ms) NULL = rozpoznana.
std::string client_schema_0005_script() {
    return R"sql(
CREATE TABLE series(target TEXT, manual INTEGER, series TEXT, grps TEXT NOT NULL, released INTEGER NOT NULL,
  pending INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(target, manual)) WITHOUT ROWID;
CREATE INDEX series_pending ON series(pending) WHERE pending = 1;
CREATE TABLE series_search(game TEXT PRIMARY KEY, retry_at INTEGER) WITHOUT ROWID;
)sql";
}

// 7-7b: kopia `/me/collections`; `pending` = zmiana z tego urządzenia czeka na wysłanie.
std::string client_schema_0006_script() {
    return R"sql(
CREATE TABLE collections(name TEXT, game TEXT, member INTEGER NOT NULL, pending INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY(name, game)) WITHOUT ROWID;
CREATE INDEX collections_pending ON collections(pending) WHERE pending = 1;
)sql";
}

// 7-25: „A / B” szukane było jako jedna nazwa, więc zapamiętane „nie znaleziono” nic nie znaczy.
std::string client_schema_0007_script() {
    return R"sql(
DELETE FROM series_search WHERE retry_at IS NOT NULL AND game IN
  (SELECT game_id FROM library WHERE title LIKE '% / %');
DELETE FROM art_search WHERE provider_game IS NULL AND title LIKE '% / %';
)sql";
}

// 8-26: serie znajduje też podobny tytuł, więc zapamiętane „nie znaleziono” nic nie znaczy. Gra znana, ale
// bez serii, ma datę wydania i zostaje.
std::string client_schema_0016_script() {
    return R"sql(
DELETE FROM series_search WHERE retry_at IS NOT NULL AND game NOT IN
  (SELECT target FROM series WHERE released <> 0);
)sql";
}

// 8-32: dane filtrów i sortowania; biblioteka przychodzi jeszcze raz w całości.
std::string client_schema_0017_script() {
    return R"sql(
ALTER TABLE library ADD COLUMN developer TEXT;
ALTER TABLE library ADD COLUMN regions_json TEXT;
ALTER TABLE library ADD COLUMN size INTEGER;
DELETE FROM meta WHERE key = 'library_rev';
)sql";
}

// 6c-2: ostatnia wersja zapisów wspólna z serwerem; `files_json` = `SaveFiles` z czasami plików na dysku.
std::string client_schema_0008_script() {
    return R"sql(
CREATE TABLE save_sync(account TEXT, game TEXT, family TEXT, core TEXT, slot INTEGER, kind TEXT,
  version INTEGER NOT NULL, files_json TEXT NOT NULL,
  PRIMARY KEY(account, game, family, core, slot, kind)) WITHOUT ROWID;
)sql";
}

std::string client_schema_0009_script() {
    return R"sql(
CREATE TABLE save_slot(account TEXT, game TEXT, slot INTEGER NOT NULL, at INTEGER NOT NULL,
  pending INTEGER NOT NULL, PRIMARY KEY(account, game)) WITHOUT ROWID;
)sql";
}

// Pytane jeszcze raz: gry bez trafienia (nowa reguła dopasowania, 7-32) i gry GOG, którym brakuje hero od
// dostawcy (7-33).
std::string client_schema_0010_script() {
    return "DELETE FROM art_search WHERE provider_game IS NULL OR target LIKE 'gog:%';\n";
}

// 7-38: gra wskazana przez gracza w serwisie grafik.
std::string client_schema_0011_script() {
    return R"sql(
CREATE TABLE art_match(target TEXT, provider TEXT, provider_game TEXT NOT NULL, title TEXT NOT NULL,
  PRIMARY KEY(target, provider)) WITHOUT ROWID;
)sql";
}

// 7-44: automatyczne logo wybierane jeszcze raz, z pominięciem innych alfabetów.
std::string client_schema_0012_script() {
    return R"sql(
DELETE FROM art_search WHERE provider = 'steamgriddb' AND target IN
  (SELECT target FROM art_choice WHERE provider = 'steamgriddb' AND kind = 'logo' AND manual = 0);
DELETE FROM art_choice WHERE provider = 'steamgriddb' AND kind = 'logo' AND manual = 0;
)sql";
}

// 8-11: wydanie pod innym tytułem → gra, w której jest wersją do wyboru.
std::string client_schema_0013_script() {
    return "CREATE TABLE IF NOT EXISTS releases(game_id TEXT PRIMARY KEY, main_id TEXT NOT NULL, title TEXT "
           "NOT NULL) WITHOUT ROWID;\nCREATE INDEX IF NOT EXISTS releases_main ON releases(main_id);\n";
}

// 6d-1: dotychczasowy gracz jest pierwszy; jego dane zostają na miejscu.
std::string client_schema_0014_script() {
    return R"sql(
CREATE TABLE accounts(id INTEGER PRIMARY KEY, name TEXT NOT NULL);
INSERT INTO accounts SELECT 1, COALESCE((SELECT value FROM settings WHERE key = 'save_account'), '');
)sql";
}

// 6d-2: zmienione ustawienia gracza, których serwer jeszcze nie ma.
std::string client_schema_0015_script() {
    return "CREATE TABLE setting_pending(key TEXT PRIMARY KEY) WITHOUT ROWID;\n";
}

// 8-52: odpowiedź sklepu Steam o grze; pusta = sklep jej nie zna. Serie gier Steam mogły być szukane bez
// klucza IGDB, więc bez dat: ujemny termin znaczy „pytaj, gdy jest klucz”.
std::string client_schema_0019_script() {
    return "CREATE TABLE steam_store(game_id TEXT PRIMARY KEY, fetched_at INTEGER NOT NULL, year INTEGER, "
           "details_json TEXT NOT NULL) WITHOUT ROWID;\n"
           "UPDATE series_search SET retry_at = -retry_at WHERE retry_at > 0 AND game LIKE 'steam:%';\n";
}

// 8-85: folder zapisów gracza w `saves/`; pusty = jeszcze stary `konto_<login>`.
std::string client_schema_0020_script() {
    return "ALTER TABLE accounts ADD COLUMN saves TEXT NOT NULL DEFAULT '';\n";
}

std::string client_schema_0018_script() {
    return R"sql(
ALTER TABLE art_choice ADD COLUMN displayed_sha256 TEXT;
CREATE TABLE rom_origins(rom_pkg TEXT PRIMARY KEY REFERENCES packages_installed(package_id) ON DELETE CASCADE,
  server_id TEXT NOT NULL) WITHOUT ROWID;
CREATE VIEW local_bindings AS SELECT b.* FROM runtime_bindings b
  LEFT JOIN rom_origins o ON o.rom_pkg = b.rom_pkg
  WHERE o.server_id IS NULL OR o.server_id = (SELECT value FROM meta WHERE key = 'server_id');
CREATE TABLE runtime_intent(server_id TEXT, game_id TEXT, variant_id INTEGER NOT NULL,
  rom_pkg TEXT NOT NULL, emulator_pkg TEXT NOT NULL, core_pkg TEXT, bios_pkgs_json TEXT NOT NULL,
  launch_profile_json TEXT NOT NULL, updated_at INTEGER NOT NULL, rel_dir TEXT NOT NULL,
  PRIMARY KEY(server_id, game_id)) WITHOUT ROWID;
)sql";
}

db::DbResult<db::Database> open_client_db(const std::filesystem::path& file) {
    return db::open_and_migrate(file, client_migrations(), kClientApplicationId);
}

db::DbResult<void> LibraryCache::server(const std::string& id, bool mixed) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (auto started = db_->execute(
            "INSERT OR IGNORE INTO rom_origins(rom_pkg, server_id) SELECT i.rom_pkg, i.server_id "
            "FROM runtime_intent i JOIN packages_installed p ON p.package_id = i.rom_pkg "
            "AND p.rel_dir = i.rel_dir ORDER BY i.updated_at DESC");
        !started) {
        return std::unexpected(started.error());
    }
    // Zapisz pochodzenie starszych instalacji jeszcze przed zmianą serwera.
    auto stamp = db_->prepare(
        "INSERT OR IGNORE INTO rom_origins(rom_pkg, server_id) SELECT package_id, ?1 "
        "FROM packages_installed WHERE package_id LIKE 'rom:%' AND ?2 = 0");
    auto scope = db_->prepare("INSERT OR REPLACE INTO meta(key,value) VALUES('server_id', ?1)");
    if (!stamp || !scope || !stamp->bind_text(1, id) || !stamp->bind_int(2, mixed ? 1 : 0) ||
        !stamp->step() || !scope->bind_text(1, id) || !scope->step()) {
        return std::unexpected(db::DbError{db::DbErrc::sql_error, 0, "błąd zapisu pochodzenia ROM-ów"});
    }
    return tx->commit();
}

// Pakiet gry GOG ma ten sam klucz co gra, gra z ROM-u wskazuje swój pakiet w `runtime_bindings`.
#define ES_INSTALLED_GAME                                                                            \
    "(l.source = 'steam' OR EXISTS (SELECT 1 FROM packages_installed p WHERE p.state = 'installed' " \
    "AND (p.package_id = l.game_id OR p.package_id = "                                               \
    "(SELECT b.rom_pkg FROM local_bindings b WHERE b.game_id = l.game_id) OR p.package_id IN "       \
    "(SELECT b.rom_pkg FROM releases r JOIN local_bindings b ON b.game_id = r.game_id "              \
    "WHERE r.main_id = l.game_id))))"

db::DbResult<void> LibraryCache::clear() {
    // Zainstalowane gry zostają do ostatniej strony (`rev` -1 = jeszcze niepotwierdzona): przerwana migawka
    // nie zabiera ich z listy bez połączenia.
    if (auto r = db_->execute("DELETE FROM library AS l WHERE NOT " ES_INSTALLED_GAME); !r) {
        return r;
    }
    if (auto r = db_->execute("UPDATE library SET rev = -1 WHERE source <> 'steam'"); !r) {
        return r;
    }
    // Serwer zaczyna numerację od nowa (np. baza przywrócona z kopii): pozostałe strumienie też od zera.
    if (auto r =
            db_->execute("INSERT OR REPLACE INTO meta(key, value) SELECT replace(key, '_rev', '_full'), '1' "
                         "FROM meta WHERE key IN ('art_rev', 'series_rev', 'collections_rev')");
        !r) {
        return r;
    }
    return db_->execute(
        "DELETE FROM meta WHERE key IN ('library_rev', 'art_rev', 'series_rev', 'collections_rev')");
}

db::DbResult<void> LibraryCache::forget() {
    auto tx = db_->begin();
    if (!tx) {
        return fail_db<void>(std::move(tx.error()));
    }
    // Grafiki i wybory poprzedniego serwera: nowy serwer może mieć inne. Klucze gier są wspólne (5c-29), więc
    // to tylko odświeżenie, nie ochrona przed pomyleniem gier. Pliki grafik zostają (nazwa = skrót treści).
    // Gry zainstalowane zostają z okładkami i danymi do uruchomienia: nowy serwer może zamilknąć, zanim
    // przyśle swoją bibliotekę. Pełna migawka i tak zastąpi całą listę.
    for (const db::Sql sql :
         {db::Sql("DELETE FROM library AS l WHERE NOT " ES_INSTALLED_GAME),
          db::Sql("DELETE FROM meta WHERE key = 'library_rev'"),
          db::Sql("DELETE FROM images WHERE game_id NOT IN (SELECT game_id FROM library)"),
          db::Sql("DELETE FROM art_choice"), db::Sql("DELETE FROM art_search"),
          db::Sql("DELETE FROM art_match"), db::Sql("DELETE FROM series"),
          db::Sql("DELETE FROM releases WHERE main_id NOT IN (SELECT game_id FROM library)"),
          db::Sql("DELETE FROM series_search"), db::Sql("DELETE FROM collections"),
          db::Sql(
              "DELETE FROM meta WHERE key IN ('art_rev', 'series_rev', 'collections_rev', 'releases_rev')"),
          // Wspólne dane gier i zapisy pozostałych graczy (6d-1) zostają.
          // Od 8-85 stan zapisów jest osobny dla serwera i konta, więc zostaje na powrót do nich.
          db::Sql("UPDATE accounts SET saves = '' WHERE id = COALESCE((SELECT CAST(value AS INTEGER) FROM "
                  "settings WHERE key = 'accounts.active'), 1)"),
          db::Sql("DELETE FROM save_sync WHERE account = "
                  "(SELECT 'konto_' || replace(value, '.', '~') FROM settings WHERE key = 'save_account')"),
          db::Sql("DELETE FROM settings WHERE key IN ('save_account', 'account.languages', "
                  "'account.regions') OR (key LIKE 'offline_game:%' AND (SELECT count(*) FROM accounts) = 1 "
                  "AND substr(key, 14) NOT IN (SELECT game_id FROM library UNION SELECT game_id FROM "
                  "releases))")}) {
        if (auto r = db_->execute(sql); !r) {
            return r;
        }
    }
    return tx->commit();
}

namespace {

db::DbResult<void> run(db::DbResult<db::Statement>& s) {
    if (!s) {
        return std::unexpected(s.error());
    }
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return {};
        }
    }
}

}  // namespace

db::DbResult<void> LibraryCache::upsert(const api::LibraryItem& item) {
    auto s = db_->prepare(
        "INSERT INTO library(game_id, source, system_id, title, sort_title, year, cover_sha256, flags, "
        "rev, genres_json, players, developer, regions_json, size) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14) ON CONFLICT(game_id) DO UPDATE "
        "SET source "
        "= "
        "excluded.source, "
        "system_id = excluded.system_id, title = excluded.title, sort_title = excluded.sort_title, "
        "year = excluded.year, cover_sha256 = excluded.cover_sha256, flags = excluded.flags, rev = "
        "excluded.rev, genres_json = excluded.genres_json, players = excluded.players, "
        "developer = excluded.developer, regions_json = excluded.regions_json, size = excluded.size");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::uint32_t flags = 0;
    for (const api::GameFlag f : item.flags) {
        flags |= api::mask_bit(f);
    }
    const auto cover = item.cover_sha256 ? crypto::sha256_from_hex(*item.cover_sha256) : std::nullopt;
    const bool bound =
        s->bind_text(1, item.id) && s->bind_text(2, api::to_string(item.source)) &&
        (item.system_id ? s->bind_text(3, *item.system_id) : s->bind_null(3)) &&
        s->bind_text(4, item.title) && s->bind_text(5, item.sort_title) &&
        (item.year ? s->bind_int(6, *item.year) : s->bind_null(6)) &&
        (cover ? s->bind_blob(7, std::as_bytes(std::span(*cover))) : s->bind_null(7)) &&
        s->bind_int(8, flags) && s->bind_int(9, item.rev) &&
        (item.genres.empty() ? s->bind_null(10) : s->bind_text(10, strings_json(item.genres))) &&
        (item.players ? s->bind_int(11, *item.players) : s->bind_null(11)) &&
        (item.developer ? s->bind_text(12, *item.developer) : s->bind_null(12)) &&
        (item.regions.empty() ? s->bind_null(13) : s->bind_text(13, strings_json(item.regions))) &&
        (item.size ? s->bind_int(14, *item.size) : s->bind_null(14));
    if (!bound) {
        return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "wiązanie wiersza biblioteki"});
    }
    return run(s);
}

db::DbResult<bool> LibraryCache::set_steam(const std::vector<api::LibraryItem>& games) {
    std::map<std::string, std::string> known;
    {
        auto s = db_->prepare("SELECT game_id, title FROM library WHERE source = 'steam'");
        if (!s) {
            return std::unexpected(std::move(s.error()));
        }
        for (;;) {
            auto row = s->step();
            if (!row) {
                return std::unexpected(std::move(row.error()));
            }
            if (!*row) {
                break;
            }
            known.emplace(s->column_text(0), s->column_text(1));
        }
    }
    std::map<std::string, std::string> now;
    for (const api::LibraryItem& g : games) {
        now.emplace(g.id, g.title);
    }
    if (known == now) {
        return false;
    }
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    if (auto r = db_->execute("DELETE FROM library WHERE source = 'steam'"); !r) {
        return std::unexpected(std::move(r.error()));
    }
    for (const api::LibraryItem& g : games) {
        if (auto r = upsert(g); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    if (auto r = db_->execute("UPDATE library SET year = (SELECT s.year FROM steam_store s WHERE s.game_id = "
                              "library.game_id) WHERE source = 'steam'");
        !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = tx->commit(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return true;
}

db::DbResult<void> LibraryCache::apply(const api::LibraryPage& page, bool clear_first) {
    auto tx = db_->begin();
    if (!tx) {
        return fail_db<void>(std::move(tx.error()));
    }
    if (clear_first) {
        if (auto r = clear(); !r) {
            return r;
        }
    }
    for (const api::LibraryItem& item : page.upserts) {
        if (auto r = upsert(item); !r) {
            return r;
        }
    }
    for (const std::string& id : page.deletes) {
        auto s = db_->prepare("DELETE FROM library WHERE game_id = ?1");
        if (!s || !s->bind_text(1, id)) {
            return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "usuwanie gry z biblioteki"});
        }
        if (auto r = run(s); !r) {
            return r;
        }
    }
    if (!page.next_cursor) {
        if (auto r = db_->execute("DELETE FROM library WHERE rev = -1 AND source <> 'steam'"); !r) {
            return r;  // nie ma ich w pełnej migawce
        }
        auto s = db_->prepare(
            "INSERT INTO meta(key, value) VALUES('library_rev', ?1) ON CONFLICT(key) DO UPDATE SET value = "
            "excluded.value");
        if (!s || !s->bind_text(1, std::to_string(page.rev))) {
            return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "zapis library_rev"});
        }
        if (auto r = run(s); !r) {
            return r;
        }
    }
    return tx->commit();
}

db::DbResult<std::optional<std::int64_t>> LibraryCache::rev() {
    auto text = db_->query_text("SELECT value FROM meta WHERE key = 'library_rev'");
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    if (!*text) {
        return std::optional<std::int64_t>{};
    }
    return std::optional<std::int64_t>(std::stoll(**text));
}

db::DbResult<std::int64_t> LibraryCache::count() {
    auto text = db_->query_text("SELECT COUNT(*) FROM library");
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    return text->has_value() ? std::stoll(**text) : 0;
}

db::DbResult<std::optional<api::LibraryItem>> LibraryCache::find(const std::string& game_id) {
    auto s = db_->prepare("SELECT " ES_LIBRARY_COLUMNS " FROM library WHERE game_id = ?1");
    if (!s || !s->bind_text(1, game_id)) {
        return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "odczyt gry"});
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row) {
        return std::optional<api::LibraryItem>{};
    }
    return std::optional<api::LibraryItem>(read_item(*s));
}

db::DbResult<std::vector<api::LibraryItem>> LibraryCache::all(bool installed_only) {
    auto s = db_->prepare("SELECT " ES_LIBRARY_COLUMNS
                          " FROM library l "
                          "WHERE ?1 = 0 OR " ES_INSTALLED_GAME
                          " "
                          "ORDER BY sort_title COLLATE NOCASE, game_id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_int(1, installed_only ? 1 : 0); !b) {
        return std::unexpected(std::move(b.error()));
    }
    std::vector<api::LibraryItem> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back(read_item(*s));
    }
}

db::DbResult<void> LibraryCache::set_releases(const std::vector<api::GameRelease>& items, std::int64_t rev) {
    auto tx = db_->begin();
    if (!tx) {
        return fail_db<void>(std::move(tx.error()));
    }
    if (auto r = db_->execute("DELETE FROM releases"); !r) {
        return r;
    }
    auto s = db_->prepare("INSERT OR REPLACE INTO releases(game_id, main_id, title) VALUES(?1, ?2, ?3)");
    auto m = db_->prepare("INSERT OR REPLACE INTO meta(key, value) VALUES('releases_rev', ?1)");
    const db::DbError failed{db::DbErrc::misuse, 0, "zapis wydań gry"};
    if (!s || !m) {
        return std::unexpected(failed);
    }
    for (const api::GameRelease& r : items) {
        if (!s->reset() || !s->bind_text(1, r.id) || !s->bind_text(2, r.main) || !s->bind_text(3, r.title) ||
            !s->step()) {
            return std::unexpected(failed);
        }
    }
    if (!m->bind_text(1, std::to_string(rev)) || !m->step()) {
        return std::unexpected(failed);
    }
    return tx->commit();
}

db::DbResult<bool> LibraryCache::releases_current(std::int64_t rev) {
    auto text = db_->query_text("SELECT value FROM meta WHERE key = 'releases_rev'");
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    return *text == std::to_string(rev);
}

db::DbResult<bool> LibraryCache::has_release(const std::vector<api::LibraryItem>& items) {
    auto s = db_->prepare("SELECT 1 FROM releases WHERE game_id = ?1");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    for (const api::LibraryItem& g : items) {
        if (!s->reset() || !s->bind_text(1, g.id)) {
            return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "odczyt wydań"});
        }
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (*row) {
            return true;
        }
    }
    return false;
}

db::DbResult<std::map<std::string, std::string>> LibraryCache::release_titles() {
    auto s = db_->prepare("SELECT main_id, group_concat(title, char(10)) FROM releases GROUP BY main_id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::map<std::string, std::string> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.emplace(s->column_text(0), s->column_text(1));
    }
}

db::DbResult<std::vector<api::GameRelease>> LibraryCache::releases_of(const std::string& main) {
    auto s = db_->prepare("SELECT game_id, title FROM releases WHERE main_id = ?1 ORDER BY title, game_id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_text(1, main); !b) {
        return std::unexpected(std::move(b.error()));
    }
    std::vector<api::GameRelease> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_text(0), main, s->column_text(1)});
    }
}

db::DbResult<std::int64_t> PlayLog::add(const std::string& game_id, std::int64_t started_at,
                                        std::int64_t ended_at) {
    auto s = db_->prepare(
        "INSERT INTO play_sessions(game_id, started_at, ended_at, uploaded) VALUES(?1, ?2, ?3, 0)");
    if (!s || !s->bind_text(1, game_id) || !s->bind_int(2, started_at) || !s->bind_int(3, ended_at)) {
        return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "zapis sesji gry"});
    }
    if (auto r = s->step(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return db_->last_insert_rowid();
}

db::DbResult<std::map<std::string, Played>> PlayLog::played() {
    auto s = db_->prepare(
        "SELECT game_id, max(ended_at), sum(max(ended_at - started_at, 0)) FROM play_sessions "
        "WHERE game_id IS NOT NULL GROUP BY game_id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::map<std::string, Played> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out[s->column_text(0)] = {s->column_int(1), s->column_int(2)};
    }
}

db::DbResult<std::vector<api::PlaySession>> PlayLog::pending(std::size_t limit) {
    auto s = db_->prepare(
        "SELECT id, game_id, started_at, ended_at FROM play_sessions WHERE uploaded = 0 ORDER BY id LIMIT "
        "?1");
    if (!s || !s->bind_int(1, static_cast<std::int64_t>(limit))) {
        return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "odczyt sesji gry"});
    }
    std::vector<api::PlaySession> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_int(0), s->column_text(1), s->column_int(2), s->column_int(3)});
    }
}

db::DbResult<void> PlayLog::mark_uploaded(const std::vector<std::int64_t>& ids) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    for (const std::int64_t id : ids) {
        auto s = db_->prepare("UPDATE play_sessions SET uploaded = 1 WHERE id = ?1");
        if (!s || !s->bind_int(1, id)) {
            return std::unexpected(db::DbError{db::DbErrc::misuse, 0, "oznaczenie sesji gry"});
        }
        if (auto r = s->step(); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    return tx->commit();
}

}  // namespace es::cli::infra
