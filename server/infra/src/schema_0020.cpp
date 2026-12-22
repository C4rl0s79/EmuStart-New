// Migracja 0020 (6b-10c): indeks gier z automatów (EmustartNXT `arcade_sets`) — nazwa zestawu → pełny tytuł,
// rodzic, zestaw z brakującymi plikami, znacznik BIOS-u albo urządzenia.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0020_script() {
    return "CREATE TABLE arcade_sets(name TEXT PRIMARY KEY, title TEXT NOT NULL, parent TEXT NOT NULL, "
           "romof TEXT NOT NULL, support INTEGER NOT NULL) WITHOUT ROWID;\n";
}

}  // namespace es::srv::infra
