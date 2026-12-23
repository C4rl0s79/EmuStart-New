#pragma once
// Opisy, studio, gatunki i rok gier z ROM-ów z publicznej bazy LaunchBox (`Metadata.zip`, 7-11, ADR 0020).
// Dopasowanie tylko po systemie i dokładnym tytule albo nazwie alternatywnej; niepewne zostają bez opisu.

#include "es/archive/archive_extractor.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace es::srv::emu {

inline constexpr std::string_view kLaunchboxUrl = "https://gamesdb.launchbox-app.com/Metadata.zip";

// Klucz tytułu: bez oznaczeń w nawiasach, przedimka i interpunkcji („Legend of Zelda, The - X (USA)” = „The
// Legend of Zelda: X”). Pusty = tytuł bez liter łacińskich, nie do dopasowania.
[[nodiscard]] std::string launchbox_key(std::string_view title);

struct LaunchboxImport {
    std::size_t games = 0;    // gry z ROM-ów w bibliotece
    std::size_t matched = 0;  // znalezione w bazie
    std::size_t changed = 0;  // zapisane na nowo
};

// Zapisuje dane z rozpakowanego `Metadata.xml`, tylko zmiany; opisy gier, które już nie pasują, znikają.
[[nodiscard]] std::expected<LaunchboxImport, std::string> import_launchbox(
    db::Database& db, const std::filesystem::path& xml, std::int64_t now_ms,
    const std::function<void(std::size_t done, std::size_t total)>& on_progress = {});

// Krok zadania `launchbox_sync`: pobranie paczki po kawałku (najwyżej raz na 7 dni), potem import. Bez nowych
// danych i nowych gier kończy od razu.
[[nodiscard]] app::JobStep launchbox_step(app::JobContext& c, db::Database& db, const EmuNet& net,
                                          const archive::ArchiveExtractor& extractor,
                                          const std::filesystem::path& dir, std::int64_t now_ms);

}  // namespace es::srv::emu
