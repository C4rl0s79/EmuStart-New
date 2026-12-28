// Migracja 0038 (8-70): spis nazw z bazy LaunchBox do wyszukiwania i dopasowania opisów poprawione przez
// administratora.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0038_script() {
    return R"sql(
CREATE TABLE launchbox_names(
  platform TEXT NOT NULL,
  key TEXT NOT NULL,
  id INTEGER NOT NULL,
  name TEXT NOT NULL,
  year INTEGER,
  PRIMARY KEY(platform, key, id)
) WITHOUT ROWID;
CREATE TABLE description_match(
  game_id INTEGER PRIMARY KEY REFERENCES games(id) ON DELETE CASCADE,
  title TEXT NOT NULL,
  launchbox_id INTEGER
);
)sql";
}

}  // namespace es::srv::infra
