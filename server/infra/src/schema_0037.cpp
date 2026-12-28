// Migracja 0037 (8-64): zaszyfrowane klucze serwisów gracza, po jednej paczce na konto.
#include "es/srv/infra/migrations.hpp"

namespace es::srv::infra {

std::string schema_0037_script() {
    return R"sql(
CREATE TABLE user_secret_vaults(
  user_id INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
  vault_id TEXT NOT NULL,
  revision INTEGER NOT NULL,
  envelope TEXT
);
)sql";
}

}  // namespace es::srv::infra
