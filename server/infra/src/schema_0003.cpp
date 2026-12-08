// Migracja 0003 (Etap 5a-5, ADR 0016 „Kontener małych plików”): lokalizacja chunka `sfc_slice`. Mały plik GOG
// z `sfcRef` jest wycinkiem `[loc_offset, loc_offset + size)` rozpakowanego kontenera SFC; kontener =
// `sfc_containers` (SHA-256 całej treści, rozmiar, SHA-256 jego chunków `gog_chunk` po kolei). `chunks` jest
// przebudowywana, bo CHECK enumu w SQLite nie da się zmienić w miejscu (nic nie odwołuje się do `chunks`
// kluczem obcym).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0003_script() {
    return expand_schema_enums(R"sql(
CREATE TABLE sfc_containers(
  sha256 BLOB PRIMARY KEY CHECK(length(sha256) = 32),
  size INTEGER NOT NULL,
  chunks BLOB NOT NULL CHECK(length(chunks) > 0 AND length(chunks) % 32 = 0)
) WITHOUT ROWID;
CREATE TABLE chunks_new(
  sha256 BLOB PRIMARY KEY CHECK(length(sha256) = 32),
  size INTEGER,
  csize INTEGER,
  comp TEXT NOT NULL CHECK(comp IN (@ChunkCompression@)),
  loc_kind TEXT NOT NULL CHECK(loc_kind IN (@ChunkLocation@)),
  loc_file_id INTEGER REFERENCES file_objects(id),
  loc_offset INTEGER,
  verified_at INTEGER,
  loc_sfc BLOB REFERENCES sfc_containers(sha256),
  CHECK((loc_kind = 'sfc_slice') = (loc_sfc IS NOT NULL AND loc_offset IS NOT NULL))
) WITHOUT ROWID;
INSERT INTO chunks_new(sha256, size, csize, comp, loc_kind, loc_file_id, loc_offset, verified_at)
  SELECT sha256, size, csize, comp, loc_kind, loc_file_id, loc_offset, verified_at FROM chunks;
DROP TABLE chunks;
ALTER TABLE chunks_new RENAME TO chunks;
CREATE INDEX chunks_loc_file_id ON chunks(loc_file_id);
CREATE INDEX chunks_loc_sfc ON chunks(loc_sfc);
)sql");
}

}  // namespace es::srv::infra
