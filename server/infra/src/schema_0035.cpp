// Migracja 0035 (8-56): kolejka rozpoznawania gier w IGDB przez serwer.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0035_script() {
    return R"sql(
CREATE TABLE igdb_search(
  game TEXT PRIMARY KEY,
  retry_at INTEGER NULL
) WITHOUT ROWID;
)sql";
}

}  // namespace es::srv::infra
