// Migracja 0032 (8-31): domyślny emulator systemu wybrany w panelu. `system_defaults` wpisuje katalog przy
// każdym starcie, więc wybór administratora ma własną tabelę.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0032_script() {
    return "CREATE TABLE system_choice(system_id TEXT PRIMARY KEY NOT NULL REFERENCES systems(id) ON DELETE "
           "CASCADE, "
           "choice_key TEXT NOT NULL) WITHOUT ROWID;\n";
}

}  // namespace es::srv::infra
