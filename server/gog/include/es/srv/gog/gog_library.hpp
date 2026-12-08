#pragma once

// Gra GOG w bibliotece i jej opisy (Etap 5a-9, ADR 0012). `ensure_game`: wiersz `games` (`source = gog`) i
// `game_ext_ids(gog, pid)` dla gry bazowej; tę samą funkcję wywoła przejęcie archiwum (5b). `refresh`: opisy
// `en` i `pl` z `description.full` v1, z kluczami `product_description_N` / `product_feature_N` rozwiązanymi
// przez `resolve_description`. Błąd sieci przerywa odświeżenie: zapisane opisy zostają.

#include "es/srv/app/games.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::gog {

// `full` produktu w języku rozwiązywanego opisu; nullopt = 404 albo brak pola; błąd = sieć.
using FullFetch = std::function<GogResult<std::optional<std::string>>(const std::string& product_id)>;

// Klucz z własnym id i obcy `product_feature_N`: usunięte. Obcy `product_description_N`: `full` produktu N,
// rozwiązany tą samą regułą (głębokość ≤ 3, cykl → `cycle`, 404 albo N spoza 6–12 cyfr → `unresolved`, bez
// żądania). Stan `resolved`/`none` przy tekście; bez tekstu po rozwiązaniu stan ustala `GameService`.
[[nodiscard]] GogResult<app::ResolvedText> resolve_description(const std::string& pid, std::string_view html,
                                                               const FullFetch& fetch);

class GogLibrary {
public:
    static constexpr std::int64_t kRecheckMs = std::int64_t{7} * 24 * 3600 * 1000;

    GogLibrary(infra::Database& db, GogApi& api, app::GameService& games, std::function<std::int64_t()> now);

    // Istniejąca gra (także usunięta przez administratora) zostaje bez zmian.
    [[nodiscard]] infra::DbResult<domain::Id> ensure_game(const std::string& pid, const std::string& title);
    // Błędy: z `GogApi` (sieć, logowanie), `internal` (baza).
    [[nodiscard]] GogResult<void> refresh(const std::string& pid, domain::Id game_id);
    // `gog_check`: gra w bibliotece i opis GOG starszy niż `kRecheckMs` (albo brak) → `refresh`.
    [[nodiscard]] GogResult<void> refresh_if_stale(const std::string& pid);

private:
    infra::LibraryStore library_;
    infra::GameStore store_;
    GogApi* api_;
    app::GameService* games_;
    std::function<std::int64_t()> now_;
};

}  // namespace es::srv::gog
