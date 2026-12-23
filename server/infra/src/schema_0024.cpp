// Migracja 0024 (7-11): źródło opisu `launchbox` w CHECK obu tabel opisów; bez nieużywanego
// `launchbox_index`.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0024_script() {
    return expand_schema_enums(R"sql(
CREATE TABLE descriptions_new(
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
INSERT INTO descriptions_new
  SELECT game_id, source, lang, text_raw, text_resolved, blocks_json, ref_state, resolved_from, fetched_at,
         checked_at FROM descriptions;
DROP TABLE descriptions;
ALTER TABLE descriptions_new RENAME TO descriptions;
CREATE TABLE description_choice_new(
  game_id INTEGER PRIMARY KEY REFERENCES games(id),
  source TEXT CHECK(source IN (@DescriptionSource@))
);
INSERT INTO description_choice_new SELECT game_id, source FROM description_choice;
DROP TABLE description_choice;
ALTER TABLE description_choice_new RENAME TO description_choice;
DROP TABLE IF EXISTS launchbox_index;
)sql");
}

}  // namespace es::srv::infra
