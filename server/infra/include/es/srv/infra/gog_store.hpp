#pragma once

// Konto GOG serwera (`gog_account`, jeden wiersz `id = 1`) i liczniki produktów do `/admin/gog/status`.
// Tokeny nie są w bazie: `token_secret_ref` to nazwa wpisu w `SecretStore` (ADR 0001).

#include "es/api/enums.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace es::srv::infra {

struct GogAccount {
    api::GogAccountState state = api::GogAccountState::disconnected;
    std::optional<std::string> gog_user_id;
    std::optional<std::string> token_secret_ref;
    std::int64_t updated_at = 0;
};

class GogStore {
public:
    explicit GogStore(Database& db) noexcept : db_(&db) {}

    // Brak wiersza = `disconnected`.
    [[nodiscard]] DbResult<GogAccount> account();
    [[nodiscard]] DbResult<void> put(const GogAccount& account);
    // Produkty posiadane (`owned = 1`) i te z pakietem w bibliotece (`current_build_id`).
    [[nodiscard]] DbResult<std::int64_t> products_owned();
    [[nodiscard]] DbResult<std::int64_t> products_ingested();

private:
    Database* db_;
};

}  // namespace es::srv::infra
