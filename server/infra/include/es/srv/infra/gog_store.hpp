#pragma once

// Konto GOG serwera (`gog_account`, jeden wiersz `id = 1`), produkty (`gog_products`) i buildy widziane przy
// sprawdzaniu (`gog_builds_seen`). Tokeny nie są w bazie: `token_secret_ref` to nazwa wpisu w `SecretStore`
// (ADR 0001).

#include "es/api/enums.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

struct GogAccount {
    api::GogAccountState state = api::GogAccountState::disconnected;
    std::optional<std::string> gog_user_id;
    std::optional<std::string> token_secret_ref;
    std::int64_t updated_at = 0;
};

// Produkt z punktu widzenia sprawdzania buildów. `kind`: `game`, `dlc`, `pack`, `other`, `unavailable` (brak
// w API GOG) albo pusty (metadane jeszcze nie pobrane).
struct GogProduct {
    std::string product_id;
    std::string kind;
    bool owned = false;
    std::optional<std::string> current_build_id;
};

// Build z `content-system…/builds` (tylko Windows).
struct GogBuild {
    std::string build_id;
    int generation = 2;
    std::optional<std::int64_t> date_published;
    std::optional<std::string> branch;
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

    // Lista posiadanych z GOG: wymienione → `owned = 1` (nowe dostają wiersz bez metadanych), reszta → 0.
    [[nodiscard]] DbResult<void> set_owned(std::span<const std::string> product_ids);
    // Posiadane bez metadanych (`kind IS NULL`), najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<std::string>> pending_meta(std::size_t limit);
    // Metadane produktu; DLC gry (już w tabeli) dostają `base_product_id`.
    [[nodiscard]] DbResult<void> set_meta(std::string_view product_id, std::string_view kind,
                                          const std::optional<std::string>& title,
                                          std::span<const std::string> dlc_ids);
    [[nodiscard]] DbResult<std::optional<GogProduct>> product(std::string_view product_id);
    // Wszystkie produkty z bieżącym slotem (do przeliczenia po zmianie interwału).
    [[nodiscard]] DbResult<std::vector<std::pair<std::string, std::optional<std::int64_t>>>> slots();
    [[nodiscard]] DbResult<void> set_slot(std::string_view product_id, std::int64_t slot,
                                          std::int64_t next_check_at);
    // Posiadane gry z terminem sprawdzenia `≤ now`, najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<std::string>> due_games(std::int64_t now, std::size_t limit);
    [[nodiscard]] DbResult<void> set_next_check(std::string_view product_id, std::int64_t at);
    [[nodiscard]] DbResult<std::vector<std::string>> owned_games();
    // Wynik sprawdzenia: buildy do `gog_builds_seen`; `picked` inny niż `current_build_id` → stan `new`
    // (do pobrania, 5a-4), o ile build nie ma już stanu.
    [[nodiscard]] DbResult<void> record_check(std::string_view product_id, std::span<const GogBuild> builds,
                                              const GogBuild* picked, std::int64_t now,
                                              const std::optional<std::string>& error);
    // Ostatnie zakończone (`completed`) odświeżenie biblioteki; najbliższy termin sprawdzenia posiadanej gry.
    [[nodiscard]] DbResult<std::optional<std::int64_t>> last_library_refresh();
    [[nodiscard]] DbResult<std::optional<std::int64_t>> next_check();

private:
    Database* db_;
};

}  // namespace es::srv::infra
