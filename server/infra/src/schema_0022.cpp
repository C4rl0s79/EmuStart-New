// Migracja 0022 (7-3, ADR 0020 rewizja 2026-12-23): wybór grafik u dostawców. Klucze API kont nigdy nie
// trafiają na serwer, więc `user_secrets` (nieużywana) znika.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0022_script() {
    // `rev` z AUTOINCREMENT: numer nigdy się nie powtarza, także po usunięciu konta, więc klient z `since`
    // nie przegapi zmiany. `provider` NULL = wybór cofnięty (wiersz zostaje, żeby cofnięcie dotarło do
    // klientów).
    return expand_schema_enums(
        "DROP TABLE user_secrets;\n"
        "CREATE TABLE art_choice(rev INTEGER PRIMARY KEY AUTOINCREMENT, user_id INTEGER NOT NULL, "
        "target TEXT NOT NULL, kind TEXT NOT NULL CHECK(kind IN ('cover', 'hero', 'logo')), "
        "animated INTEGER NOT NULL CHECK(animated IN (0, 1)), "
        "provider TEXT CHECK(provider IN (@ArtProvider@)), ref TEXT NOT NULL, "
        "UNIQUE(target, kind, animated, user_id));\n"
        "CREATE TRIGGER users_delete_art AFTER DELETE ON users BEGIN "
        "DELETE FROM art_choice WHERE user_id = OLD.id; END;\n");
}

}  // namespace es::srv::infra
