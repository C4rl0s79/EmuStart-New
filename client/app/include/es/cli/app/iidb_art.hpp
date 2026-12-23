#pragma once

// Grafiki z iiDB (7-8): klucz gracza, nagłówek `X-API-Key`.

#include "es/cli/app/art_provider.hpp"

namespace es::cli::app {

inline constexpr std::string_view kIidbApi = "https://iidb-api.iisu.network/api/v1/";
inline constexpr std::string_view kIidbFiles = "https://assets.iisu.network/";

[[nodiscard]] ArtProviderClient iidb_art(const storage::SecretValue& key, const ArtSend& send);

}  // namespace es::cli::app
