// Migracja 0040 (8-83): serwer pobiera z IGDB także tła, więc gry już rozpoznane sprawdza jeszcze raz.
// Zapytanie dostają tylko te, którym czegoś brakuje.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0040_script() {
    return "UPDATE igdb_search SET retry_at = 0;\n";
}

}  // namespace es::srv::infra
