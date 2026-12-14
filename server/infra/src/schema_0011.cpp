// Migracja 0011 (5c-12): `gog_extras.decision` bez `exclude_auto`, z `pending` (czeka na decyzję
// administratora). Dawne `exclude_auto` → `include`: najbliższe pobranie liczy decyzję od nowa (stare wersje
// gier → `pending`).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0011_script() {
    return expand_schema_enums(R"sql(
CREATE TABLE gog_extras_new(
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
INSERT INTO gog_extras_new
  SELECT product_id, extra_id, name, type, size, md5, class,
         CASE decision WHEN 'exclude_auto' THEN 'include' ELSE decision END, admin_override
  FROM gog_extras;
DROP TABLE gog_extras;
ALTER TABLE gog_extras_new RENAME TO gog_extras;
)sql");
}

}  // namespace es::srv::infra
