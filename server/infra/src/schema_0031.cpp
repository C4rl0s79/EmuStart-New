// Migracja 0031 (6d-2): ustawienia gracza wspólne dla jego urządzeń. Znaczenie kluczy zna tylko klient.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0031_script() {
    return "CREATE TABLE user_settings(user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE, "
           "key TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(user_id, key)) WITHOUT ROWID;\n";
}

}  // namespace es::srv::infra
