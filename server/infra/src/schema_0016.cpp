// Migracja 0016: szybki skan ROM-ów (6b-4). Wersje ROM-ów pamiętają korzeń i klucz skanu (system + ścieżka
// względna), żeby kolejny skan je rozpoznał; korzeń pamięta foldery, których system nie został rozpoznany.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0016_script() {
    return "ALTER TABLE rom_variants ADD COLUMN root_id INTEGER REFERENCES library_roots(id);\n"
           "ALTER TABLE rom_variants ADD COLUMN scan_key TEXT;\n"
           "ALTER TABLE rom_variants ADD COLUMN seen_at INTEGER;\n"
           "CREATE UNIQUE INDEX rom_variants_scan_key ON rom_variants(scan_key);\n"
           "CREATE INDEX rom_variants_root ON rom_variants(root_id);\n"
           "ALTER TABLE library_roots ADD COLUMN unknown_json TEXT;\n";
}

}  // namespace es::srv::infra
