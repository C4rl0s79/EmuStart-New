// Migracja 0023 (7-7): serie gier. `user_id` 0 = wspólny wynik automatyczny, inaczej poprawka konta.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0023_script() {
    // `name` NULL = wpis cofnięty, '' = gra bez serii. `rev` jak w `art_choice`: numer nigdy się nie
    // powtarza.
    return "CREATE TABLE game_series(rev INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL, "
           "game TEXT NOT NULL, name TEXT, grp TEXT NOT NULL, released INTEGER NOT NULL, "
           "UNIQUE(game, user_id));\n"
           "CREATE TRIGGER users_delete_series AFTER DELETE ON users BEGIN "
           "DELETE FROM game_series WHERE user_id = OLD.id; END;\n";
}

}  // namespace es::srv::infra
