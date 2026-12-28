#pragma once
// Wydania emulatorów i rdzeni u wydawców (6b-8b, port EmustartNXT `emucatalog.latest` i `emustore.needed`).
// Tu tylko odczyt odpowiedzi źródeł i wybór pozycji — bez sieci (sieć i zapis: zadanie `emu_check`).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

// Pozycja do trzymania na serwerze: emulator z katalogu (`emulator_id`) albo rdzeń RetroArcha (`core`).
struct NeededItem {
    std::string emulator_id;  // puste = rdzeń
    std::string core;         // nazwa rdzenia (bez `_libretro`), puste = emulator
    std::vector<std::string> systems;
    friend bool operator==(const NeededItem&, const NeededItem&) = default;
};

// Systemy z biblioteki ROM-ów (`rom_variants`) → wybór domyślny systemu (`system_defaults`, najwyższy
// priorytet: emulator albo `core:<nazwa>`) + wszystkie rdzenie z katalogu dla tego systemu (alternatywy na
// kliencie); RetroArch, gdy potrzebny jakikolwiek rdzeń. Decyzja użytkownika 2026-12-21: tylko potrzebne.
[[nodiscard]] std::expected<std::vector<NeededItem>, std::string> needed_items(
    db::Database& db, const EmulatorCatalog& catalog);

// Czy serwer nie pobrał jeszcze którejś z potrzebnych pozycji, np. po skanie z nową platformą (8-74).
[[nodiscard]] std::expected<bool, std::string> any_item_missing(db::Database& db,
                                                                const std::vector<NeededItem>& items);

// Najnowsze wydanie pozycji u wydawcy.
struct LatestRelease {
    std::string version;
    std::string url;                             // adres zasobu (https)
    std::string asset;                           // nazwa pliku zasobu
    std::optional<crypto::Sha256Digest> digest;  // GitHub `digest` (sha256:…); brak = TOFU
};

// GitHub `releases/latest` (JSON): zasób pasujący do `asset_regex`; tag kroczący (`latest`, `continuous`,
// `preview`, `nightly`) → `tag@RRRR-MM-DD` z `published_at`. Szkic (`draft`) i pre-release odrzucane (decyzja
// 2026-12-21: tylko wydania release).
[[nodiscard]] std::expected<LatestRelease, std::string> parse_github_release(std::string_view json,
                                                                             std::string_view asset_regex);
// Dolphin: najwyższy tag `\d{4}[a-z]?` z listy tagów GitHuba → paczka `dl.dolphin-emu.org`.
[[nodiscard]] std::expected<LatestRelease, std::string> parse_dolphin_tags(std::string_view json);
// Eden: strona wydań — wersja `vX.Y.Z(-rcN)` z adresu `stable.eden-emu.dev` i zasób pasujący do
// `asset_regex`.
[[nodiscard]] std::expected<LatestRelease, std::string> parse_eden_page(std::string_view html,
                                                                        std::string_view asset_regex);
// Buildbot nightly: wersja = `nightly-RRRRMMDD` z nagłówka `Last-Modified` (RFC 1123).
[[nodiscard]] std::expected<std::string, std::string> buildbot_version(std::string_view last_modified);
// Adres paczki buildbota nightly: RetroArch (`x86_64/RetroArch.7z`) albo rdzeń
// (`x86_64/latest/<rdzeń>_libretro.dll.zip`).
[[nodiscard]] std::string buildbot_url(std::string_view core);

}  // namespace es::srv::emu
