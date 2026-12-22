// Migracja 0019 (6b-8a): `emulators` z nowymi wartościami enumów w CHECK — rodziny Eden, Citron, Azahar,
// Xenia, shadPS4 i źródła `buildbot_nightly`, `dolphin_cdn`, `eden_page` (port katalogu EmustartNXT;
// RetroArch i rdzenie nightly — decyzja użytkownika 2026-12-21). Bazy założone wcześniej mają w CHECK starą
// listę.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0019_script() {
    return expand_schema_enums(R"sql(
CREATE TABLE emulators_new(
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
INSERT INTO emulators_new
  SELECT id, family, display, source_type, source_ref, asset_regex, update_policy, savestate_rule_json, keep_globs
  FROM emulators;
DROP TABLE emulators;
ALTER TABLE emulators_new RENAME TO emulators;
)sql");
}

}  // namespace es::srv::infra
