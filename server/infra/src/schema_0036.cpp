// Migracja 0036 (8-58): gry ze Steama, o które pytali klienci; serwer nie ma ich w bibliotece.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0036_script() {
    return R"sql(
CREATE TABLE igdb_titles(
  game TEXT PRIMARY KEY,
  title TEXT NOT NULL,
  asked_at INTEGER NOT NULL
) WITHOUT ROWID;
CREATE TRIGGER igdb_titles_delete AFTER DELETE ON igdb_titles BEGIN
  DELETE FROM game_series WHERE user_id = 0 AND target = OLD.game;
  DELETE FROM igdb_search WHERE game = OLD.game;
END;
)sql";
}

}  // namespace es::srv::infra
