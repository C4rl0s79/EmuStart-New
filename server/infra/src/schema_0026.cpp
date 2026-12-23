// Migracja 0026 (7-7c): wiele serii na grę i serie nadrzędne. Tabela powstaje od nowa: nic do niej jeszcze
// nie zapisywało. Wyzwalacz `users_delete_series` z 0023 działa dalej (ta sama nazwa tabeli i kolumny).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0026_script() {
    // `target` = klucz gry albo `series:<nazwa>`; `series` NULL = wpis cofnięty, '[]' = bez serii.
    return "DROP TABLE game_series;\n"
           "CREATE TABLE game_series(rev INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL, "
           "target TEXT NOT NULL, series TEXT, grps TEXT NOT NULL, released INTEGER NOT NULL, "
           "UNIQUE(target, user_id));\n";
}

}  // namespace es::srv::infra
