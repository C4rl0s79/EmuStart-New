// Migracja 0027 (7-7b): kolekcje gracza. Wiersz = „gra należy / nie należy”; `rev` jak w `game_series`.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0027_script() {
    return "CREATE TABLE user_collections(rev INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL "
           "REFERENCES users(id) ON DELETE CASCADE, name TEXT NOT NULL, game TEXT NOT NULL, "
           "member INTEGER NOT NULL, UNIQUE(user_id, name, game));\n"
           "CREATE INDEX user_collections_user ON user_collections(user_id);\n";
}

}  // namespace es::srv::infra
