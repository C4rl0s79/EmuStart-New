#pragma once
// Dopasowanie opisu gry z ROM-u poprawione przez administratora, dla wszystkich graczy (8-70). Zmienia tylko
// nazwę, po której LaunchBox i IGDB szukają gry; tekstu nikt nie wpisuje.

#include "es/api/dto.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace es::srv::emu {

// Numer zmiany dopasowań: zadanie, które w trakcie pracy zobaczy inny, nie zapisuje starego wyniku.
[[nodiscard]] db::DbResult<std::string> description_match_rev(db::Database& db);

// Brak gry albo gra spoza ROM-ów = `not_found`.
[[nodiscard]] std::expected<api::DescriptionCandidates, api::ErrorCode> find_description(
    db::Database& db, std::string_view game_key, const std::string& query);

// Kasuje dotychczasowe opisy z obu źródeł; nowe pobierają `launchbox_sync` i dane z IGDB.
[[nodiscard]] std::expected<void, api::ErrorCode> set_description_match(db::Database& db,
                                                                        std::string_view game_key,
                                                                        const api::DescriptionMatch& match,
                                                                        std::string_view actor,
                                                                        std::int64_t now_ms);

}  // namespace es::srv::emu
