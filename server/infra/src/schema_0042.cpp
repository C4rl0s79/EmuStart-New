// Migracja 0042 (A4-12): jednorazowa zaszyfrowana paczka klucza sejfu w kodzie parowania urządzenia.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0042_script() {
    return "ALTER TABLE enroll_codes ADD COLUMN vault_transfer TEXT;\n";
}

}  // namespace es::srv::infra
