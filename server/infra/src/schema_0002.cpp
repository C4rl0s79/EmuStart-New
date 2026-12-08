// Migracja 0002 (Etap 5a-4): indeks `chunk_md5c(sha256)`. Serwowanie i GC chunka `gog_chunk` szukają jego
// `md5c` (nazwy pliku w `<gog_root>/chunks/`) po SHA-256; bez indeksu to pełny przegląd tabeli.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0002_script() {
    return "CREATE INDEX chunk_md5c_sha256 ON chunk_md5c(sha256);";
}

}  // namespace es::srv::infra
