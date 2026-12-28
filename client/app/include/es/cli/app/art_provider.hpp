#pragma once

// Dostawca grafik widziany przez klienta (7-5, ADR 0020): rozpoznanie gry i lista grafik danego rodzaju,
// zawsze jedno zapytanie na wywołanie, żeby polecenia gracza wchodziły między nie. Widoki nie znają
// dostawców.

#include "es/api/dto.hpp"
#include "es/catalog/art.hpp"
#include "es/cli/app/art_sources.hpp"

#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Typy i dopasowanie tytułów: wspólna implementacja w libs/catalog (8-55).
using catalog::ArtAsk;
using catalog::ArtCandidate;
using catalog::ArtFail;
using catalog::ArtGame;
using catalog::ArtItem;
using catalog::ArtPage;
using catalog::ArtProviderClient;
using catalog::identify_game;
using catalog::pick_game;
using catalog::rank_games;
using catalog::search_phrases;
using catalog::title_key;
using catalog::title_names;
using catalog::title_start;
using catalog::without_edition;

// Gra z klucza biblioteki: „steam:<numer>”, „emu:<platforma>:<skrót>”.
[[nodiscard]] ArtGame art_game(std::string_view game_id, std::string title, std::optional<int> year);

[[nodiscard]] ArtProviderClient steamgriddb(const storage::SecretValue& key, const ArtSend& send);

// Dostawcy, do których gracz ma klucz, w kolejności szukania (ADR 0020).
// Libretro nie wymaga klucza i jest zawsze. `lists` = katalog list plików Libretro; `tgdb_reserve` = ile
// zapytań z miesięcznej puli TheGamesDB zostawić (automat).
[[nodiscard]] std::vector<ArtProviderClient> art_providers(const storage::SecretStore* keys,
                                                           const ArtSend& send,
                                                           const std::filesystem::path& lists,
                                                           int tgdb_reserve = 0);
[[nodiscard]] std::string_view art_label(api::ArtProvider provider);
// Błąd z odpowiedzi serwisu; nullopt = 200 albo 404 (brak gry).
[[nodiscard]] std::optional<ArtFail> art_failure(const net::NetResult<net::Response>& res);

// Adres pliku u dostawcy; nullopt = tego dostawcy ta wersja programu jeszcze nie obsługuje.
[[nodiscard]] std::optional<std::string> art_url(api::ArtProvider provider, std::string_view ref);
[[nodiscard]] std::vector<std::string> art_file_hosts();

}  // namespace es::cli::app
