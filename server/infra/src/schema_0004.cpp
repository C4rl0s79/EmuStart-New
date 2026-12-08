// Migracja 0004 (Etap 5a-8, ADR 0001 „Extras”, ADR 0016 `root_file`): pliki extras GOG pobrane do
// `<gog_root>/extras/<pid>/`. Wiersz łączy plik GOG (`extra_id`, `file_id`, rozmiar z API — zaokrąglony,
// tylko do wykrycia zmiany) z obiektem pliku i listą SHA-256 jego chunków po 1 MiB (manifest `gogx:<pid>`;
// wiersze `chunks` mogą wskazywać inną kopię tej samej treści).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0004_script() {
    return expand_schema_enums(R"sql(
CREATE TABLE gog_extra_files(
  product_id TEXT NOT NULL,
  extra_id TEXT NOT NULL,
  file_id TEXT NOT NULL,
  api_size INTEGER NOT NULL,
  name TEXT NOT NULL,
  object_id INTEGER NOT NULL REFERENCES file_objects(id),
  chunks BLOB NOT NULL CHECK(length(chunks) % 32 = 0),
  PRIMARY KEY(product_id, extra_id, file_id)
) WITHOUT ROWID;
)sql");
}

}  // namespace es::srv::infra
