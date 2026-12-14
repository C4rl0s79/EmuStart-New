// Migracja 0012 (5c-14): `gog_extras.unavailable` — GOG nie wydaje pliku pozycji (puste extras w sklepie);
// bez ponawiania przy automatycznym sprawdzaniu, do ręcznego pobrania gry.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0012_script() {
    return "ALTER TABLE gog_extras ADD COLUMN unavailable INTEGER NOT NULL DEFAULT 0;";
}

}  // namespace es::srv::infra
