// Migracja 0039 (8-75): wydania rozłączone albo połączone ręcznie przez administratora.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0039_script() {
    return R"sql(
CREATE TABLE release_fix(
  game_id INTEGER PRIMARY KEY REFERENCES games(id) ON DELETE CASCADE,
  target_id INTEGER REFERENCES games(id) ON DELETE CASCADE
);
)sql";
}

}  // namespace es::srv::infra
