#pragma once

// Dopasowanie gry po tytule i kontrakt dostawcy grafik (7-5, ADR 0020), wspólne dla klienta i serwera (8-55):
// jedna reguła, więc gra rozpoznana po jednej stronie jest tą samą grą po drugiej.

#include "es/api/enums.hpp"
#include "es/net/public_https.hpp"

#include <algorithm>
#include <chrono>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::catalog {

using ArtSend = std::function<net::NetResult<net::Response>(const net::PublicRequest&)>;

// Tytuł do porównań: bez tagów w nawiasach, znaków i akcentów, przedimek z końca na początek, liczby rzymskie
// jako arabskie („Legend of Zelda, The - Part III (USA)” → „thelegendofzeldapart3”).
[[nodiscard]] std::string title_key(std::string_view title);
// „Nazwa / Druga nazwa” (tak zapisuje automaty FBNeo) → cały tytuł i każda nazwa; inaczej sam tytuł. Najwyżej
// 8 nazw.
[[nodiscard]] std::vector<std::string> title_names(const std::string& title);
// Klucz początku tytułu, bez podtytułu i numeru: „Mega Man X 2 - Coś (USA)” → „megamanx”.
[[nodiscard]] std::string title_start(std::string_view title);
// Tytuł bez dopisku wydania z końca: „A 2 Gold” → „A 2”, „A: Definitive Edition” → „A”.
[[nodiscard]] std::string without_edition(const std::string& title);

struct ArtGame {
    std::string title;
    std::optional<int> year;
    std::string steam_app;      // numer w Steam: dopasowanie bez porównywania tytułów
    std::string system{};       // platforma gry z ROM-u („snes”)
    bool reissue_year = false;  // rok wznowienia ze sklepu (GOG): pomaga wybrać wpis, niczego nie odrzuca
};
struct ArtCandidate {
    std::string id;  // numer gry u dostawcy
    std::string title;
    std::optional<int> year;
};
// Coraz krótsze zapytania o ten sam tytuł, gdy pełny nic nie daje (reguła z PyLinksWeb).
[[nodiscard]] std::vector<std::string> search_phrases(std::string_view title);
// Wyniki od najbardziej podobnego do gry. Tylko do okna wyboru: automat w tle bierze wyłącznie pewne
// (`pick_game`).
void rank_games(const ArtGame& game, std::vector<ArtCandidate>& found);
// Ten sam tytuł, a rok (gdy znany) różny najwyżej o 2; z kilku wpisów najbliższy rok, przy równym pierwszy
// z listy. Kilka wpisów i nieznany rok gry = brak wyboru.
[[nodiscard]] std::optional<std::string> pick_game(const ArtGame& game,
                                                   const std::vector<ArtCandidate>& found);

struct ArtFail {
    enum class Why { rejected, limited, unavailable } why = Why::unavailable;
    std::chrono::seconds retry_after{60};  // `limited`
};

// Grafika na liście dostawcy; `ref` i `thumb` do `art_url`, `thumb` pusty = brak miniatury, którą da się
// odczytać.
struct ArtItem {
    std::string ref;
    std::string thumb;
    int w = 0;
    int h = 0;
    std::string author;
    bool latin = true;  // false: serwis podał język pisany innym alfabetem
};
struct ArtPage {
    std::vector<ArtItem> items;
    bool more = false;
};
struct ArtAsk {
    api::MediaKind kind = api::MediaKind::cover;
    bool animated = false;
    int page = 0;
};

struct ArtProviderClient {
    api::ArtProvider provider = api::ArtProvider::steamgriddb;
    std::chrono::milliseconds interval{0};  // odstęp między zapytaniami o kolejne gry
    std::vector<api::MediaKind> kinds{api::MediaKind::cover, api::MediaKind::hero, api::MediaKind::logo};
    bool animated = false;  // ma też animowane
    [[nodiscard]] bool offers(api::MediaKind kind, bool moving = false) const {
        return (animated || !moving) && std::ranges::contains(kinds, kind);
    }
    bool extra = false;  // wolny i mało wnosi: pytany po pozostałych, w osobnym etapie
    // Numer gry u dostawcy; nullopt = dostawca jej nie ma albo dopasowanie nie jest pewne.
    std::function<std::expected<std::optional<std::string>, ArtFail>(const ArtGame&)> identify;
    // Gry o podobnym tytule, do wyboru przez gracza.
    std::function<std::expected<std::vector<ArtCandidate>, ArtFail>(const ArtGame&)> search;
    // Strona grafik, od najlepszej.
    std::function<std::expected<ArtPage, ArtFail>(const std::string& id, const ArtAsk&)> art;
};

// `identify` dla całego tytułu, potem dla każdej nazwy z „A / B”, na końcu dla tytułu bez dopisku wydania.
[[nodiscard]] std::expected<std::optional<std::string>, ArtFail> identify_game(
    const ArtProviderClient& provider, const ArtGame& game);

}  // namespace es::catalog
