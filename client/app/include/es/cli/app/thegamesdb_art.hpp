#pragma once

// Grafiki z TheGamesDB (7-10): klucz gracza w adresie (API nie daje innej drogi) i miesięczna pula zapytań.

#include "es/cli/app/art_provider.hpp"

namespace es::cli::app {

inline constexpr std::string_view kTgdbApi = "https://api.thegamesdb.net/";
inline constexpr std::string_view kTgdbFiles = "https://cdn.thegamesdb.net/images/";

// `reserve`: tyle zapytań z puli zostaje nietkniętych; 0 = wybór ręczny, bez pilnowania.
[[nodiscard]] ArtProviderClient thegamesdb_art(const storage::SecretValue& key, const ArtSend& send,
                                               int reserve);

}  // namespace es::cli::app
