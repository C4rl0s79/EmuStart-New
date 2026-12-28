#pragma once

// Opis, studio, data i gatunki gry Steam ze sklepu Steam (8-52): serwer tych gier nie zna. Bez klucza, tylko
// numer gry w adresie. Trasa sklepu nie jest udokumentowana i ma limit zapytań, więc pytamy o jedną grę naraz
// (8-77: w tle o wszystkie zainstalowane), a odpowiedź zostaje w bazie klienta.

#include "es/api/dto.hpp"
#include "es/cli/app/art_provider.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

inline constexpr std::string_view kSteamStoreHost = "store.steampowered.com";
inline constexpr std::int64_t kSteamStoreFresh = 14LL * 24 * 3600 * 1000;  // ms

// „10 października 2007” → „2007-10-10”; nullopt = data nieznana albo opisowa („Wkrótce”).
[[nodiscard]] std::optional<std::string> steam_date(std::string_view text);

// `game_id` = „steam:<numer>”; nullopt = sklep nie zna tej gry (usunięta ze sprzedaży).
[[nodiscard]] std::expected<std::optional<api::GameDetails>, ArtFail> fetch_steam_details(
    const std::string& game_id, const std::string& title, const ArtSend& send);

struct SteamStoreEntry {
    std::int64_t fetched_at = 0;
    std::optional<api::GameDetails> details;  // nullopt = sklep nie zna gry
};
// nullopt = jeszcze niepytany.
[[nodiscard]] std::optional<SteamStoreEntry> steam_store_entry(db::Database& db, const std::string& game_id);
// Zainstalowana gra, o którą warto teraz zapytać: najpierw niepytane, potem najstarsza odpowiedź.
[[nodiscard]] std::optional<std::string> next_steam_store(db::Database& db, std::int64_t now);
[[nodiscard]] bool save_steam_store(db::Database& db, const std::string& game_id,
                                    const SteamStoreEntry& entry);

}  // namespace es::cli::app
