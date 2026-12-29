// Migracja 0041 (8-102): na serwerze, na którym stare wersje już czekają na usunięcie, pierwsze usuwanie
// wymaga zgody w panelu.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0041_script() {
    return "INSERT OR REPLACE INTO settings(key, value) SELECT 'gc.held', '1' "
           "WHERE EXISTS (SELECT 1 FROM package_versions WHERE state = 'retiring');\n";
}

}  // namespace es::srv::infra
