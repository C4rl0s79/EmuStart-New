// Migracja 0025 (6b-20): największa liczba graczy do filtra biblioteki.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0025_script() {
    return "ALTER TABLE game_meta ADD COLUMN players INTEGER;";
}

}  // namespace es::srv::infra
