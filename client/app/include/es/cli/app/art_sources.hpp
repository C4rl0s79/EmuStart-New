#pragma once

// Dostawcy grafik wymagający własnego klucza gracza (7-4, ADR 0020). Klucze są tylko na tym komputerze, w
// sejfie
// `<root>/data/keys.bin` (DPAPI); serwer ich nie zna.

#include "es/api/enums.hpp"
#include "es/catalog/art.hpp"
#include "es/net/public_https.hpp"
#include "es/storage/secret_store.hpp"

#include <chrono>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct ArtSource {
    api::ArtProvider provider = api::ArtProvider::steamgriddb;
    std::string_view label;
    std::string_view about;     // co daje, jednym zdaniem dla gracza
    std::string_view key_page;  // strona, na której gracz dostaje klucz
    std::string_view key_label;
    std::string_view secret_label;  // drugie pole; klucz to wtedy „pierwsze:drugie”
};

// Dostawca pojawia się tu razem ze swoim wdrożeniem (kroki 7-5…7-10).
[[nodiscard]] std::span<const ArtSource> art_sources();
[[nodiscard]] std::vector<std::string> art_key_hosts();
[[nodiscard]] std::string art_key_name(api::ArtProvider provider);  // nazwa w sejfie

enum class KeyCheck { saved, malformed, rejected, unavailable, not_saved };

using catalog::ArtSend;
// Czy dostawca przyjmuje klucz (`saved` = tak); niczego nie zapisuje.
[[nodiscard]] KeyCheck check_key(api::ArtProvider provider, std::string_view key, const ArtSend& send);
// Pyta dostawcę, czy przyjmuje klucz, i dopiero wtedy zapisuje go w sejfie. Każdy inny wynik zostawia
// poprzedni klucz.
[[nodiscard]] KeyCheck check_and_save_key(storage::SecretStore& keys, api::ArtProvider provider,
                                          std::string_view key, const ArtSend& send);

// Pobieranie plików (8-53): pliki iiDB tylko dla gracza z własnym kluczem, który serwis właśnie przyjmuje
// (sprawdzane co 10 minut), a SteamGridDB i TheGamesDB dla gracza, który podał do nich klucz (8-65). Bez
// tego odpowiedź 401 bez wychodzenia do sieci. Każde pobranie pliku od
// dostawcy idzie tędy.
[[nodiscard]] ArtSend art_files(
    const storage::SecretStore* keys, ArtSend api, ArtSend files,
    std::function<std::chrono::steady_clock::time_point()> now = std::chrono::steady_clock::now);

}  // namespace es::cli::app
