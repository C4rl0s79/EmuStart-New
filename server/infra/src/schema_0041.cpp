// Migracja 0041 (8-102): na serwerze, który już przechowuje pliki, pierwsze usuwanie
// wymaga zgody w panelu.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0041_script() {
    return "INSERT OR REPLACE INTO settings(key, value) SELECT 'gc.held', '1' "
           "WHERE EXISTS (SELECT 1 FROM chunks) OR EXISTS (SELECT 1 FROM package_versions);\n";
}

}  // namespace es::srv::infra
