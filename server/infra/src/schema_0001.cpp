// Migracja 0001: pełny schemat server.sqlite z docs/db/server-schema.md (rewizja 2026-11-25).
//
// Kolumny enumów mają `CHECK(kol IN (...))` generowany z X-macro `ES_API_ENUMS` (ADR 0013, C-10): w skrypcie
// stoi znacznik `@NazwaEnumu@`, podmieniany na listę nazw z drogi. Znacznik spoza rejestru zostaje w tekście
// i psuje migrację (test sprawdza, że żaden nie został). Skrypt nie zawiera danych z zewnątrz; wykonuje go
// wyłącznie silnik migracji (migrations.cpp).
//
// Konwencje przy luce w dokumencie schematu (ten sam wybór w każdej tabeli):
//  - czas `INTEGER` (ms UTC), rozmiary i liczniki `INTEGER`, hashe `BLOB`, reszta `TEXT`;
//  - kolumna klucza obcego bez „NULL” w dokumencie jest `NOT NULL`; kolumna enumu bez „NULL” jest `NOT NULL`;
//  - klucze obce bez `ON DELETE` w dokumencie zostają bez akcji (domyślne NO ACTION).

#include "es/api/enums.hpp"
#include "es/srv/infra/migrations.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

namespace {

template <class E>
std::string quoted_names() {
    std::string out;
    for (std::size_t i = 0; i < api::enum_count<E>; ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += '\'';
        out += api::EnumTraits<E>::names[i];
        out += '\'';
    }
    return out;
}

#define ES_SCHEMA_ENUM(Type, LIST) {#Type, quoted_names<api::Type>()},
const std::vector<std::pair<std::string_view, std::string>>& enum_lists() {
    static const std::vector<std::pair<std::string_view, std::string>> lists = {
        ES_API_ENUMS(ES_SCHEMA_ENUM, ES_SCHEMA_ENUM)};
    return lists;
}
#undef ES_SCHEMA_ENUM

// ---------------------------------------------------------------------------------------------- konta i
// urządzenia
constexpr std::string_view kAccounts = R"sql(
CREATE TABLE users(
  id INTEGER PRIMARY KEY,
  login TEXT NOT NULL UNIQUE CHECK(length(login) BETWEEN 3 AND 32 AND login NOT GLOB '*[^a-z0-9._-]*'),
  pw_hash TEXT NOT NULL,
  role TEXT NOT NULL CHECK(role IN (@UserRole@)),
  steam_id64 TEXT UNIQUE,
  created_at INTEGER NOT NULL,
  disabled_at INTEGER
);
CREATE TABLE devices(
  id INTEGER PRIMARY KEY,
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  name TEXT NOT NULL CHECK(length(name) BETWEEN 1 AND 64),
  state TEXT NOT NULL CHECK(state IN (@DeviceState@)),
  token_hash BLOB UNIQUE CHECK(length(token_hash) = 32),
  created_at INTEGER NOT NULL,
  last_seen INTEGER,
  revoked_at INTEGER,
  CHECK(revoked_at IS NULL OR state = 'revoked')
);
CREATE INDEX devices_user_id ON devices(user_id);
CREATE TABLE access_tokens(
  token_hash BLOB PRIMARY KEY CHECK(length(token_hash) = 32),
  device_id INTEGER NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
  expires_at INTEGER NOT NULL
) WITHOUT ROWID;
CREATE INDEX access_tokens_expires_at ON access_tokens(expires_at);
CREATE TABLE enroll_codes(
  id INTEGER PRIMARY KEY,
  code_hash BLOB NOT NULL UNIQUE CHECK(length(code_hash) = 32),
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  created_by TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  used_at INTEGER
);
CREATE TABLE enroll_pending(
  id INTEGER PRIMARY KEY,
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  device_name TEXT NOT NULL CHECK(length(device_name) BETWEEN 1 AND 64),
  poll_hash BLOB NOT NULL UNIQUE CHECK(length(poll_hash) = 32),
  peer_addr TEXT,
  zone TEXT NOT NULL CHECK(zone IN (@NetworkZone@)),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  decided_at INTEGER,
  decided_by TEXT,
  allowed INTEGER CHECK(allowed IN (0, 1)),
  device_id INTEGER REFERENCES devices(id) ON DELETE SET NULL,
  token_issued_at INTEGER
);
-- R3-07: unieważnione urządzenie, urządzenie bez zgody i wyłączone konto nie mają ważnych tokenów dostępu.
CREATE TRIGGER devices_revoke_tokens AFTER UPDATE OF revoked_at, state ON devices
WHEN NEW.revoked_at IS NOT NULL OR NEW.state <> 'active'
BEGIN
  DELETE FROM access_tokens WHERE device_id = NEW.id;
END;
CREATE TRIGGER users_disable_tokens AFTER UPDATE OF disabled_at ON users
WHEN NEW.disabled_at IS NOT NULL
BEGIN
  DELETE FROM access_tokens WHERE device_id IN (SELECT id FROM devices WHERE user_id = NEW.id);
END;
CREATE TABLE auth_throttle(
  zone TEXT NOT NULL CHECK(zone IN (@NetworkZone@)),
  addr TEXT NOT NULL,
  login TEXT NOT NULL,
  fails INTEGER NOT NULL DEFAULT 0,
  window_start INTEGER NOT NULL DEFAULT 0,
  blocked_until INTEGER NOT NULL DEFAULT 0,
  block_level INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY(zone, addr, login)
) WITHOUT ROWID;
CREATE TABLE user_secrets(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  provider TEXT NOT NULL CHECK(provider IN ('steamgriddb', 'igdb')),
  secret_ref TEXT NOT NULL,
  updated_at INTEGER,
  PRIMARY KEY(user_id, provider)
) WITHOUT ROWID;
)sql";

// ---------------------------------------------------------------------------------------------- biblioteka,
// opisy, grafiki
constexpr std::string_view kLibrary = R"sql(
CREATE TABLE games(
  id INTEGER PRIMARY KEY,
  source TEXT NOT NULL CHECK(source IN (@GameSource@)),
  system_id TEXT REFERENCES systems(id),
  title TEXT,
  sort_title TEXT,
  year INTEGER,
  flags INTEGER NOT NULL DEFAULT 0,
  cover_sha256 BLOB CHECK(length(cover_sha256) = 32),
  rev INTEGER NOT NULL,
  updated_at INTEGER,
  deleted INTEGER DEFAULT 0
);
CREATE INDEX games_rev ON games(rev);
CREATE INDEX games_source_sort_title ON games(source, sort_title);
CREATE INDEX games_system_sort_title ON games(system_id, sort_title);
CREATE TABLE game_ext_ids(
  game_id INTEGER NOT NULL REFERENCES games(id),
  source TEXT NOT NULL,
  ext_id TEXT NOT NULL,
  PRIMARY KEY(source, ext_id)
) WITHOUT ROWID;
CREATE INDEX game_ext_ids_game_id ON game_ext_ids(game_id);
CREATE TABLE game_meta(
  game_id INTEGER PRIMARY KEY REFERENCES games(id),
  developer TEXT,
  publisher TEXT,
  genres_json TEXT,
  release_date TEXT,
  serial TEXT
);
CREATE TABLE descriptions(
  game_id INTEGER NOT NULL REFERENCES games(id),
  source TEXT NOT NULL CHECK(source IN (@DescriptionSource@)),
  lang TEXT NOT NULL,
  text_raw TEXT,
  text_resolved TEXT,
  blocks_json TEXT,
  ref_state TEXT NOT NULL CHECK(ref_state IN (@DescriptionRefState@)),
  resolved_from TEXT,
  fetched_at INTEGER,
  checked_at INTEGER,
  PRIMARY KEY(game_id, source, lang)
) WITHOUT ROWID;
CREATE TABLE description_choice(
  game_id INTEGER PRIMARY KEY REFERENCES games(id),
  source TEXT CHECK(source IN (@DescriptionSource@))
);
CREATE TABLE media(
  id INTEGER PRIMARY KEY,
  sha256 BLOB UNIQUE CHECK(length(sha256) = 32),
  mime TEXT,
  w INTEGER,
  h INTEGER,
  animated INTEGER,
  bytes INTEGER,
  rel_path TEXT
);
CREATE TABLE media_variants(
  media_id INTEGER NOT NULL REFERENCES media(id),
  variant TEXT NOT NULL CHECK(variant IN (@MediaVariant@)),
  sha256 BLOB CHECK(length(sha256) = 32),
  rel_path TEXT,
  PRIMARY KEY(media_id, variant)
);
CREATE TABLE game_media(
  game_id INTEGER NOT NULL REFERENCES games(id),
  kind TEXT NOT NULL CHECK(kind IN (@MediaKind@)),
  media_id INTEGER NOT NULL REFERENCES media(id),
  source TEXT NOT NULL CHECK(source IN (@MediaSource@)),
  fetched_by INTEGER REFERENCES users(id) ON DELETE SET NULL,
  is_default INTEGER,
  PRIMARY KEY(game_id, kind, media_id)
);
CREATE TABLE user_media_choice(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  game_id INTEGER NOT NULL REFERENCES games(id),
  kind TEXT NOT NULL CHECK(kind IN (@MediaKind@)),
  media_id INTEGER NOT NULL REFERENCES media(id),
  PRIMARY KEY(user_id, game_id, kind)
) WITHOUT ROWID;
CREATE TABLE launchbox_index(
  platform TEXT NOT NULL,
  name_key TEXT NOT NULL,
  lb_id INTEGER NOT NULL,
  PRIMARY KEY(platform, name_key, lb_id)
) WITHOUT ROWID;
CREATE TABLE change_log(
  rev INTEGER PRIMARY KEY AUTOINCREMENT,
  entity TEXT,
  entity_id INTEGER,
  op TEXT,
  UNIQUE(entity, entity_id)
);
)sql";

// ---------------------------------------------------------------------------------------------- pakiety,
// magazyn, GOG
constexpr std::string_view kPackages = R"sql(
CREATE TABLE packages(
  id TEXT PRIMARY KEY,
  kind TEXT NOT NULL CHECK(kind IN (@PackageKind@)),
  game_id INTEGER REFERENCES games(id),
  title TEXT,
  current_version_id INTEGER REFERENCES package_versions(id)
);
CREATE INDEX packages_game_id ON packages(game_id);
CREATE INDEX packages_kind ON packages(kind);
CREATE TABLE package_versions(
  id INTEGER PRIMARY KEY,
  package_id TEXT NOT NULL REFERENCES packages(id),
  index_sha256 BLOB NOT NULL UNIQUE CHECK(length(index_sha256) = 32),
  label TEXT,
  source_json TEXT,
  state TEXT NOT NULL CHECK(state IN (@VersionState@)),
  created_at INTEGER,
  committed_at INTEGER,
  retire_after INTEGER,
  revoked_at INTEGER
);
CREATE INDEX package_versions_package_state ON package_versions(package_id, state);
CREATE INDEX package_versions_state_retire ON package_versions(state, retire_after);
CREATE TABLE version_units(
  version_id INTEGER NOT NULL REFERENCES package_versions(id) ON DELETE CASCADE,
  unit_key TEXT NOT NULL,
  manifest_sha256 BLOB CHECK(length(manifest_sha256) = 32),
  PRIMARY KEY(version_id, unit_key)
) WITHOUT ROWID;
CREATE INDEX version_units_manifest ON version_units(manifest_sha256);
CREATE TABLE manifests(
  sha256 BLOB PRIMARY KEY CHECK(length(sha256) = 32),
  files INTEGER,
  size INTEGER,
  chunks INTEGER,
  rel_path TEXT
) WITHOUT ROWID;
CREATE TABLE chunks(
  sha256 BLOB PRIMARY KEY CHECK(length(sha256) = 32),
  size INTEGER,
  csize INTEGER,
  comp TEXT NOT NULL CHECK(comp IN (@ChunkCompression@)),
  loc_kind TEXT NOT NULL CHECK(loc_kind IN (@ChunkLocation@)),
  loc_file_id INTEGER REFERENCES file_objects(id),
  loc_offset INTEGER,
  verified_at INTEGER
) WITHOUT ROWID;
CREATE INDEX chunks_loc_file_id ON chunks(loc_file_id);
CREATE TABLE chunk_md5c(
  md5c BLOB NOT NULL,
  csize INTEGER NOT NULL,
  size INTEGER NOT NULL,
  sha256 BLOB NOT NULL CHECK(length(sha256) = 32),
  PRIMARY KEY(md5c, csize, size)
) WITHOUT ROWID;
CREATE TABLE gc_runs(
  id INTEGER PRIMARY KEY,
  started_at INTEGER,
  phase TEXT,
  frozen_list_path TEXT,
  finished_at INTEGER,
  error TEXT
);
CREATE TABLE gog_account(
  id INTEGER PRIMARY KEY CHECK(id = 1),
  gog_user_id TEXT,
  state TEXT NOT NULL CHECK(state IN (@GogAccountState@)),
  token_secret_ref TEXT,
  updated_at INTEGER
);
CREATE TABLE gog_products(
  product_id TEXT PRIMARY KEY,
  title TEXT,
  kind TEXT,
  base_product_id TEXT,
  owned INTEGER,
  generation INTEGER,
  check_slot INTEGER,
  next_check_at INTEGER,
  last_checked_at INTEGER,
  current_build_id TEXT,
  last_error TEXT
) WITHOUT ROWID;
CREATE INDEX gog_products_next_check ON gog_products(next_check_at);
CREATE INDEX gog_products_base ON gog_products(base_product_id);
CREATE TABLE gog_builds_seen(
  product_id TEXT NOT NULL,
  os TEXT NOT NULL,
  build_id TEXT NOT NULL,
  generation INTEGER,
  date_published INTEGER,
  branch TEXT,
  state TEXT,
  PRIMARY KEY(product_id, os, build_id)
) WITHOUT ROWID;
CREATE TABLE gog_extras(
  product_id TEXT NOT NULL,
  extra_id TEXT NOT NULL,
  name TEXT,
  type TEXT,
  size INTEGER,
  md5 BLOB,
  class TEXT NOT NULL CHECK(class IN (@ExtrasClass@)),
  decision TEXT NOT NULL CHECK(decision IN (@ExtrasDecision@)),
  admin_override INTEGER DEFAULT 0,
  PRIMARY KEY(product_id, extra_id)
) WITHOUT ROWID;
CREATE TABLE gog_redist(
  dep_id TEXT PRIMARY KEY,
  package_id TEXT NOT NULL REFERENCES packages(id),
  updated_at INTEGER
) WITHOUT ROWID;
CREATE TABLE gog_game_redist(
  product_id TEXT NOT NULL,
  dep_id TEXT NOT NULL,
  PRIMARY KEY(product_id, dep_id)
) WITHOUT ROWID;
)sql";

// ---------------------------------------------------------------------------------------------- korzenie,
// emulacja
constexpr std::string_view kRootsAndEmulation = R"sql(
CREATE TABLE library_roots(
  id INTEGER PRIMARY KEY,
  kind TEXT NOT NULL CHECK(kind IN (@LibraryRootKind@)),
  path TEXT NOT NULL UNIQUE,
  label TEXT,
  system_hint TEXT,
  io_threads INTEGER DEFAULT 2,
  scan_interval_h INTEGER DEFAULT 24,
  adopted_at INTEGER,
  created_at INTEGER,
  last_scan_at INTEGER
);
CREATE UNIQUE INDEX library_roots_single_gog ON library_roots(kind) WHERE kind = 'gog';
CREATE TABLE file_objects(
  id INTEGER PRIMARY KEY,
  vol_serial INTEGER,
  file_id BLOB,
  size INTEGER,
  mtime_ns INTEGER,
  links INTEGER,
  sha256 BLOB CHECK(length(sha256) = 32),
  crc32 INTEGER,
  sha1 BLOB,
  inner_json TEXT,
  state TEXT NOT NULL CHECK(state IN (@RootFileState@)),
  flags INTEGER DEFAULT 0,
  indexed_at INTEGER,
  UNIQUE(vol_serial, file_id)
);
CREATE INDEX file_objects_sha256 ON file_objects(sha256);
CREATE INDEX file_objects_state ON file_objects(state);
CREATE TABLE root_file_paths(
  id INTEGER PRIMARY KEY,
  root_id INTEGER NOT NULL REFERENCES library_roots(id),
  rel_path TEXT,
  object_id INTEGER NOT NULL REFERENCES file_objects(id),
  seen_at INTEGER,
  UNIQUE(root_id, rel_path)
);
CREATE INDEX root_file_paths_object ON root_file_paths(object_id);
CREATE TABLE gog_adoption(
  id INTEGER PRIMARY KEY CHECK(id = 1),
  root_id INTEGER NOT NULL REFERENCES library_roots(id),
  state TEXT NOT NULL CHECK(state IN (@ServerJobState@)),
  phase TEXT,
  source_path TEXT,
  target_path TEXT,
  marker_backup TEXT,
  started_at INTEGER,
  finished_at INTEGER,
  summary_json TEXT
);
CREATE TABLE adopt_records(
  product_id TEXT PRIMARY KEY,
  build_id TEXT,
  state TEXT NOT NULL CHECK(state IN ('pending', 'importing', 'imported', 'incomplete', 'skipped', 'failed')),
  chunks_total INTEGER,
  chunks_done INTEGER,
  bytes_done INTEGER,
  error TEXT
) WITHOUT ROWID;
CREATE TABLE systems(
  id TEXT PRIMARY KEY,
  name TEXT,
  family TEXT,
  kind TEXT,
  exts TEXT,
  libretro_db TEXT,
  launchbox_platform TEXT,
  data_rev INTEGER
) WITHOUT ROWID;
CREATE TABLE rom_variants(
  id INTEGER PRIMARY KEY,
  game_id INTEGER NOT NULL REFERENCES games(id),
  system_id TEXT NOT NULL REFERENCES systems(id),
  name TEXT,
  base_title TEXT,
  regions_json TEXT,
  languages_json TEXT,
  revision TEXT,
  tags INTEGER,
  trans_lang TEXT,
  trans_by TEXT,
  trans_version TEXT,
  serial TEXT,
  discs INTEGER,
  size INTEGER,
  dat_entry_id INTEGER,
  verified INTEGER,
  group_source TEXT
);
CREATE INDEX rom_variants_game_id ON rom_variants(game_id);
CREATE INDEX rom_variants_system_base_title ON rom_variants(system_id, base_title);
CREATE TABLE rom_files(
  variant_id INTEGER NOT NULL REFERENCES rom_variants(id) ON DELETE CASCADE,
  pkg_path TEXT NOT NULL,
  object_id INTEGER NOT NULL REFERENCES file_objects(id),
  PRIMARY KEY(variant_id, pkg_path)
) WITHOUT ROWID;
CREATE INDEX rom_files_object ON rom_files(object_id);
CREATE TABLE variant_overrides(
  variant_id INTEGER PRIMARY KEY REFERENCES rom_variants(id),
  game_id INTEGER NOT NULL REFERENCES games(id),
  set_at INTEGER,
  actor TEXT
) WITHOUT ROWID;
CREATE TABLE user_variant_choice(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  game_id INTEGER NOT NULL REFERENCES games(id),
  variant_id INTEGER NOT NULL REFERENCES rom_variants(id),
  PRIMARY KEY(user_id, game_id)
) WITHOUT ROWID;
CREATE TABLE user_prefs(
  user_id INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
  rom_regions_json TEXT,
  rom_languages_json TEXT,
  prefer_translation INTEGER DEFAULT 0,
  show_hidden_variants INTEGER DEFAULT 0
);
CREATE TABLE rom_identity(
  variant_id INTEGER NOT NULL REFERENCES rom_variants(id),
  method TEXT NOT NULL CHECK(method IN (@RomIdentityMethod@)),
  value TEXT NOT NULL,
  PRIMARY KEY(method, value)
) WITHOUT ROWID;
CREATE INDEX rom_identity_variant ON rom_identity(variant_id);
CREATE TABLE dat_sources(
  id INTEGER PRIMARY KEY,
  kind TEXT NOT NULL CHECK(kind IN (@DatKind@)),
  system_id TEXT,
  version TEXT,
  sha256 BLOB CHECK(length(sha256) = 32),
  loaded_at INTEGER
);
CREATE TABLE dat_entries(
  dat_id INTEGER NOT NULL REFERENCES dat_sources(id) ON DELETE CASCADE,
  name TEXT,
  set_name TEXT,
  serial TEXT,
  size INTEGER,
  crc32 INTEGER,
  sha1 BLOB
);
CREATE INDEX dat_entries_sha1 ON dat_entries(sha1);
CREATE INDEX dat_entries_crc32_size ON dat_entries(crc32, size);
CREATE INDEX dat_entries_set_name ON dat_entries(set_name);
CREATE INDEX dat_entries_serial ON dat_entries(serial);
CREATE TABLE emulators(
  id TEXT PRIMARY KEY,
  family TEXT NOT NULL CHECK(family IN (@EmulatorFamily@)),
  display TEXT,
  source_type TEXT NOT NULL CHECK(source_type IN (@ReleaseSourceType@)),
  source_ref TEXT,
  asset_regex TEXT,
  update_policy TEXT NOT NULL CHECK(update_policy IN (@UpdatePolicy@)),
  savestate_rule_json TEXT,
  keep_globs TEXT,
  CHECK(family <> 'mame' OR update_policy = 'manual')
) WITHOUT ROWID;
CREATE TABLE emulator_releases(
  id INTEGER PRIMARY KEY,
  emulator_id TEXT NOT NULL REFERENCES emulators(id),
  channel TEXT NOT NULL CHECK(channel IN (@ReleaseChannel@)),
  version TEXT,
  source_url TEXT,
  source_commit TEXT,
  source_digest BLOB,
  sha256 BLOB NOT NULL CHECK(length(sha256) = 32),
  verified_by TEXT NOT NULL CHECK(verified_by IN (@VerificationMethod@)),
  state TEXT NOT NULL CHECK(state IN (@EmulatorReleaseState@)),
  hold_reason TEXT CHECK(hold_reason IN (@ReleaseHoldReason@)),
  savestate_version TEXT,
  revoked_at INTEGER,
  package_version_id INTEGER REFERENCES package_versions(id),
  fetched_at INTEGER,
  UNIQUE(emulator_id, channel, version)
);
CREATE INDEX emulator_releases_state ON emulator_releases(state);
CREATE TABLE cores(
  name TEXT PRIMARY KEY,
  display TEXT,
  systems_json TEXT,
  info_display_version TEXT
) WITHOUT ROWID;
CREATE TABLE system_defaults(
  system_id TEXT NOT NULL REFERENCES systems(id),
  choice_key TEXT NOT NULL,
  priority INTEGER,
  PRIMARY KEY(system_id, choice_key)
) WITHOUT ROWID;
CREATE TABLE user_system_choice(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  system_id TEXT NOT NULL,
  choice_key TEXT,
  PRIMARY KEY(user_id, system_id)
) WITHOUT ROWID;
CREATE TABLE user_game_choice(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  game_id INTEGER NOT NULL REFERENCES games(id),
  choice_key TEXT,
  PRIMARY KEY(user_id, game_id)
) WITHOUT ROWID;
CREATE TABLE emulator_policy(
  emulator_id TEXT NOT NULL REFERENCES emulators(id),
  section TEXT NOT NULL,
  key TEXT NOT NULL,
  value TEXT,
  value_type TEXT,
  domain_json TEXT,
  PRIMARY KEY(emulator_id, section, key)
) WITHOUT ROWID;
CREATE TABLE bios_files(
  sha256 BLOB PRIMARY KEY CHECK(length(sha256) = 32),
  rel_path TEXT,
  size INTEGER,
  md5 BLOB,
  crc32 INTEGER,
  known_name TEXT,
  system_id TEXT,
  verified TEXT NOT NULL CHECK(verified IN (@BiosVerification@))
) WITHOUT ROWID;
CREATE TABLE bios_requirements(
  system_id TEXT NOT NULL,
  name TEXT NOT NULL,
  md5 BLOB,
  required INTEGER,
  PRIMARY KEY(system_id, name)
) WITHOUT ROWID;
)sql";

// ---------------------------------------------------------------------------------------------- konto,
// klient, zadania
constexpr std::string_view kClientAndJobs = R"sql(
CREATE TABLE user_game_stats(
  user_id INTEGER NOT NULL,
  game_id INTEGER NOT NULL,
  playtime_s INTEGER,
  last_played INTEGER,
  favorite INTEGER,
  PRIMARY KEY(user_id, game_id)
) WITHOUT ROWID;
CREATE TABLE user_steam_games(
  user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  game_id INTEGER NOT NULL REFERENCES games(id),
  PRIMARY KEY(user_id, game_id)
) WITHOUT ROWID;
CREATE TABLE play_sessions(
  device_id INTEGER NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
  client_session_id INTEGER NOT NULL,
  user_id INTEGER,
  game_id INTEGER,
  started_at INTEGER,
  ended_at INTEGER,
  PRIMARY KEY(device_id, client_session_id)
) WITHOUT ROWID;
CREATE INDEX play_sessions_user_game ON play_sessions(user_id, game_id);
CREATE TABLE device_media(
  device_id INTEGER NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
  game_id INTEGER NOT NULL,
  kind TEXT NOT NULL CHECK(kind IN (@MediaKind@)),
  sha256 BLOB CHECK(length(sha256) = 32),
  source TEXT NOT NULL CHECK(source IN (@MediaFetchSource@)),
  fetched_at INTEGER,
  PRIMARY KEY(device_id, game_id, kind)
) WITHOUT ROWID;
CREATE TABLE device_installs(
  device_id INTEGER NOT NULL,
  package_id TEXT NOT NULL,
  index_sha256 BLOB CHECK(length(index_sha256) = 32),
  state TEXT NOT NULL CHECK(state IN (@InstallState@)),
  updated_at INTEGER,
  PRIMARY KEY(device_id, package_id)
) WITHOUT ROWID;
CREATE TABLE device_jobs(
  device_id INTEGER NOT NULL,
  job_id INTEGER NOT NULL,
  package_id TEXT,
  kind TEXT NOT NULL CHECK(kind IN (@JobKind@)),
  state TEXT NOT NULL CHECK(state IN (@JobState@)),
  done INTEGER,
  total INTEGER,
  rate_bps INTEGER,
  eta_s INTEGER,
  error TEXT,
  updated_at INTEGER,
  PRIMARY KEY(device_id, job_id)
) WITHOUT ROWID;
CREATE TABLE client_releases(
  version TEXT PRIMARY KEY,
  published_at INTEGER,
  release_json BLOB NOT NULL,
  signature BLOB NOT NULL,
  package_version_id INTEGER REFERENCES package_versions(id),
  fetched_at INTEGER
) WITHOUT ROWID;
CREATE TABLE jobs(
  id INTEGER PRIMARY KEY,
  kind TEXT NOT NULL CHECK(kind IN (@ServerJobKind@)),
  target TEXT,
  state TEXT NOT NULL CHECK(state IN (@ServerJobState@)),
  priority INTEGER,
  attempts INTEGER,
  next_run_at INTEGER,
  progress_done INTEGER,
  progress_total INTEGER,
  error TEXT,
  created_at INTEGER,
  updated_at INTEGER
);
CREATE INDEX jobs_state_next_run ON jobs(state, next_run_at);
CREATE INDEX jobs_kind_target ON jobs(kind, target);
CREATE TABLE job_checkpoints(
  job_id INTEGER NOT NULL REFERENCES jobs(id) ON DELETE CASCADE,
  key TEXT NOT NULL,
  value TEXT,
  PRIMARY KEY(job_id, key)
) WITHOUT ROWID;
CREATE TABLE settings(
  key TEXT PRIMARY KEY,
  value TEXT
) WITHOUT ROWID;
CREATE TABLE audit_log(
  id INTEGER PRIMARY KEY,
  at INTEGER,
  actor TEXT,
  user_id INTEGER,
  device_id INTEGER,
  action TEXT,
  detail TEXT
);
CREATE INDEX audit_log_at ON audit_log(at);
)sql";

}  // namespace

std::string expand_schema_enums(std::string_view text) {
    std::string out;
    out.reserve(text.size() * 2);
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '@') {
            out.push_back(text[i++]);
            continue;
        }
        const std::size_t close = text.find('@', i + 1);
        bool replaced = false;
        if (close != std::string_view::npos) {
            const std::string_view name = text.substr(i + 1, close - i - 1);
            for (const auto& [enum_name, list] : enum_lists()) {
                if (enum_name == name) {
                    out += list;
                    i = close + 1;
                    replaced = true;
                    break;
                }
            }
        }
        if (!replaced) {
            out.push_back(text[i++]);  // nieznany znacznik zostaje i psuje migrację
        }
    }
    return out;
}

std::string schema_0001_script() {
    std::string script;
    for (const std::string_view part : {kAccounts, kLibrary, kPackages, kRootsAndEmulation, kClientAndJobs}) {
        script += expand_schema_enums(part);
    }
    return script;
}

}  // namespace es::srv::infra
