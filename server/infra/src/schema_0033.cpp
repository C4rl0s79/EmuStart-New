// Migracja 0033 (8-32): lista gier dostaje producenta, regiony i rozmiar. Każda gra z listy trafia do
// dziennika zmian, więc klienci, którzy mają już listę bez tych danych, pobiorą ją w całości.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0033_script() {
    return "INSERT OR REPLACE INTO change_log(entity, entity_id, op) "
           "SELECT 'game', id, 'upsert' FROM games WHERE deleted = 0 AND main_id IS NULL ORDER BY id;\n"
           "UPDATE games SET rev = (SELECT c.rev FROM change_log c WHERE c.entity = 'game' AND c.entity_id = "
           "games.id) WHERE deleted = 0 AND main_id IS NULL;\n";
}

}  // namespace es::srv::infra
