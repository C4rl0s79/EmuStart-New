#pragma once

// IGDB (7-7, ADR 0020): token Twitcha i zapytania z kluczem gracza oraz rozpoznawanie serii gier. Reguły
// serii przeniesione z EmustartNXT (`igdbseries.py`): seria = kolekcja IGDB, franczyza tylko opisuje grupę
// serii.

#include "es/api/dto.hpp"
#include "es/catalog/art.hpp"
#include "es/storage/secret_store.hpp"

#include <boost/json/array.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::catalog {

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
    std::string system;               // „” = PC
    std::vector<std::string> others;  // tytuły pozostałych wydań tej samej gry (8-20)
};
struct SeriesInfo {
    std::string id;
    std::string slug;                 // identyfikator gry w IGDB, „” = gry tam nie ma
    std::string base_slug;            // gra bazowa edycji
    std::vector<std::string> series;  // pusta = gra bez serii
    std::vector<std::string> groups;  // światy i marki, np. „Dungeons & Dragons”
    std::int64_t order = 0;           // sekundy UTC; remake i port mają datę oryginału, 0 = nieznana
};

using SeriesParents = std::map<std::string, std::vector<std::string>>;  // seria → serie nadrzędne

struct SeriesFound {
    std::vector<SeriesInfo> games;
    SeriesParents parents;
    bool partial = false;  // Wikidata nie odpowiedziała: są tylko serie z IGDB
};

// Dopisuje poziom wyżej; zapętlenie i powtórzenie są pomijane.
void add_parent(SeriesParents& parents, const std::string& child, const std::string& parent);
// Zostawia tylko najniższe poziomy: nazwa będąca (w `parents`) nad inną z `below` odpada.
void drop_ancestors(std::vector<std::string>& names, const std::vector<std::string>& below,
                    const SeriesParents& parents);

// Dopisuje `found` do znanych serii nadrzędnych i zwraca wpisy zmienionych serii w kształcie, który przyjmuje
// serwer.
[[nodiscard]] std::vector<api::GameSeries> parent_entries(const SeriesParents& found, SeriesParents& known);
// Wpis gry; data spoza zakresu kontraktu = nieznana.
[[nodiscard]] api::GameSeries series_entry(const SeriesInfo& game);

// Numer platformy w IGDB; nullopt = platformy nie ma na liście, więc nie rozstrzyga ona dopasowania.
[[nodiscard]] std::optional<int> igdb_platform(std::string_view system);

// Serie paczki gier (najlepiej do 100). Błąd = nic nie wiadomo o żadnej z nich, nigdy „brak serii”.
[[nodiscard]] std::expected<SeriesFound, ArtFail> find_series(const IgdbQuery& query,
                                                              const std::vector<SeriesGame>& games);

// Opisy (streszczenie i fabuła, po angielsku) i okładki gier po `slug`. Gry bez obu w wyniku nie ma.
struct IgdbExtras {
    std::string text;
    std::string cover;  // adres pliku; „” = brak
    std::string hero;   // tło, tak samo
};
[[nodiscard]] std::expected<std::map<std::string, IgdbExtras>, ArtFail> igdb_extras(
    const IgdbQuery& query, const std::vector<std::string>& slugs);

// Serwis pytany przez `recognise_series` obok IGDB.
inline constexpr std::string_view kWikidataHost = "query-next.wikidata.org";
inline constexpr std::string_view kIgdbImageHost = "images.igdb.com";  // pliki okładek, bez klucza

using SeriesResult = std::expected<SeriesFound, ArtFail>;

// `query` pusta = brak klucza IGDB: tylko gry Steam z Wikidaty. Awaria IGDB = błąd, awaria Wikidaty =
// `partial`.
[[nodiscard]] SeriesResult recognise_series(const IgdbQuery& query, const ArtSend& send,
                                            const std::vector<SeriesGame>& games);

}  // namespace es::catalog
