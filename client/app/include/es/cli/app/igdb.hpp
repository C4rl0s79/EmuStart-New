#pragma once

// IGDB (7-7, ADR 0020): token Twitcha i zapytania z kluczem gracza oraz rozpoznawanie serii gier. Reguły
// serii przeniesione z EmustartNXT (`igdbseries.py`): seria = kolekcja IGDB, franczyza tylko opisuje grupę
// serii.

#include "es/cli/app/art_provider.hpp"

#include <boost/json/array.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

using IgdbQuery = std::function<std::expected<boost::json::array, ArtFail>(std::string_view endpoint,
                                                                           const std::string& body)>;

// `key` = „identyfikator:sekret”. Token tylko w pamięci i odświeżany po wygaśnięciu, najwyżej 4 zapytania na
// sekundę w całym programie. Bezpieczne z wielu wątków.
[[nodiscard]] IgdbQuery igdb(const storage::SecretValue& key, const ArtSend& send);

// Okładki i grafiki promocyjne (tła); logo i animacji IGDB nie ma. Zrzut ekranu nigdy nie jest tłem (ADR
// 0020).
[[nodiscard]] ArtProviderClient igdb_art(const IgdbQuery& query);

struct SeriesGame {
    std::string id;  // klucz gry w bibliotece („gog:…”, „steam:…”, „emu:…”)
    std::string title;
    std::string system;  // „” = PC
};
struct SeriesInfo {
    std::string id;
    std::string series;      // „” = gra bez serii
    std::string group;       // franczyza, np. „Dungeons & Dragons”
    std::int64_t order = 0;  // sekundy UTC; remake i port mają datę oryginału, 0 = nieznana
};

// Numer platformy w IGDB; nullopt = platformy nie ma na liście, więc nie rozstrzyga ona dopasowania.
[[nodiscard]] std::optional<int> igdb_platform(std::string_view system);

// Serie paczki gier (najlepiej do 50). Błąd = nic nie wiadomo o żadnej z nich, nigdy „brak serii”.
[[nodiscard]] std::expected<std::vector<SeriesInfo>, ArtFail> find_series(
    const IgdbQuery& query, const std::vector<SeriesGame>& games);

}  // namespace es::cli::app
