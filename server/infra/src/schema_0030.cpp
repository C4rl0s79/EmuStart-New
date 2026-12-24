// Migracja 0030 (8-11): wydania jednej gry pod różnymi tytułami. `launchbox_id` = pozycja w bazie LaunchBox,
// `main_id` = gra, w której to wydanie jest wersją do wyboru (puste = gra stoi na liście sama).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0030_script() {
    return "ALTER TABLE games ADD COLUMN launchbox_id INTEGER;\n"
           "ALTER TABLE games ADD COLUMN main_id INTEGER REFERENCES games(id);\n"
           "CREATE INDEX games_main ON games(main_id) WHERE main_id IS NOT NULL;\n";
}

}  // namespace es::srv::infra
