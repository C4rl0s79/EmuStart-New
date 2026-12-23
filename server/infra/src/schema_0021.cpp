// Migracja 0021 (6b-16): konta połączone z Google i zaproszenia na adres e-mail (strona serwera).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0021_script() {
    return "CREATE TABLE google_links(user_id INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE, "
           "sub TEXT NOT NULL UNIQUE, email TEXT NOT NULL, linked_at INTEGER NOT NULL);\n"
           "CREATE TABLE web_invites(id INTEGER PRIMARY KEY, email TEXT NOT NULL UNIQUE, "
           "user_id INTEGER REFERENCES users(id) ON DELETE CASCADE, "
           "token_hash BLOB NOT NULL UNIQUE CHECK(length(token_hash) = 32), "
           "created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL);\n";
}

}  // namespace es::srv::infra
