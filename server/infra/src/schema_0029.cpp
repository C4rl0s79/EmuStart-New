// Migracja 0029 (6c-3): slot zapisów, w którym gracz gra, wspólny dla urządzeń konta.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0029_script() {
    return "CREATE TABLE save_slots(user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE, game "
           "TEXT NOT NULL, slot INTEGER NOT NULL, at INTEGER NOT NULL, PRIMARY KEY(user_id, game)) WITHOUT "
           "ROWID;\n";
}

}  // namespace es::srv::infra
