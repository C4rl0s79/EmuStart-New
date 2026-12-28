#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0034_script() {
    return R"sql(
CREATE TABLE libretro_snapshot(
  name TEXT PRIMARY KEY REFERENCES cores(name),
  snapshot TEXT NOT NULL,
  info TEXT NOT NULL,
  license TEXT NOT NULL,
  experimental INTEGER NOT NULL,
  active INTEGER NOT NULL
) WITHOUT ROWID;
)sql";
}

}  // namespace es::srv::infra
