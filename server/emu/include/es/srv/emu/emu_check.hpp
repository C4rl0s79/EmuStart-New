#pragma once
// Zadanie `emu_check` (6b-8b): najnowsze wydania potrzebnych emulatorów u wydawców, pobranie paczki na
// serwer, SHA-256 (zgodność z `digest` GitHuba albo TOFU), decyzja ADR 0017 i wpis w `emulator_releases`. Bez
// rozpakowania i pakietów (6b-8c). Rdzenie RetroArcha: wersja z buildbota sprawdzana i paczka pobierana, wpis
// — w 6b-8c (tabela wydań obejmuje tylko emulatory).

#include "es/db/sqlite.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/release_source.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>

namespace es::srv::emu {

struct EmuNet {
    std::function<net::NetResult<net::Response>(const net::PublicRequest&)> send;
    std::function<net::NetResult<net::Response>(const net::PublicRequest&, const std::filesystem::path&,
                                                std::uint64_t)>
        send_to_file;
};

inline constexpr std::uint64_t kMaxEmulatorDownload = std::uint64_t{2} << 30U;  // 2 GiB na paczkę

// Wynik jednej pozycji (linia logu): wersja, stan i co zrobiono.
struct EmuCheckResult {
    std::string item;     // id emulatora albo `core:<nazwa>`
    std::string version;  // najnowsza wersja u wydawcy
    std::string outcome;  // np. „nowe wydanie, czeka na zatwierdzenie”, „bez zmian”, „odrzucone: …”
};

// Najnowsze wydanie pozycji u wydawcy (sieć przez `net.send`).
[[nodiscard]] std::expected<LatestRelease, std::string> latest_release(const EmuNet& net,
                                                                       const EmulatorDef* emulator,
                                                                       std::string_view core);

// Sprawdza pozycję `items[index]`: nowa wersja → pobranie do `<dir>/<pozycja>/<wersja>/<zasób>`, skrót, wpis.
[[nodiscard]] std::expected<EmuCheckResult, std::string> check_item(
    db::Database& db, const EmulatorCatalog& catalog, const EmuNet& net, const std::filesystem::path& dir,
    const NeededItem& item, std::int64_t now_ms);

}  // namespace es::srv::emu
