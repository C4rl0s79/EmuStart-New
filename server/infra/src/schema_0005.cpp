// Migracja 0005 (Etap 5b-4a, ADR 0016 „Weryfikacja archiwum GOG w tle”): stan weryfikacji magazynu GOG (jeden
// wiersz: wynik ostatniego przeglądu katalogów, naprawy) i indeks kolejności sprawdzania chunków.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0005_script() {
    return R"sql(
CREATE TABLE gog_verify_state(
  id INTEGER PRIMARY KEY CHECK(id = 1),
  scanned_at INTEGER,
  orphan_files INTEGER NOT NULL DEFAULT 0,
  orphan_bytes INTEGER NOT NULL DEFAULT 0,
  bad_total INTEGER NOT NULL DEFAULT 0,
  last_bad_at INTEGER
);
INSERT INTO gog_verify_state(id) VALUES(1);
CREATE INDEX chunks_loc_kind_verified_at ON chunks(loc_kind, verified_at);
)sql";
}

}  // namespace es::srv::infra
