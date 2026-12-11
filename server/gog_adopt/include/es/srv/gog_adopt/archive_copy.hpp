#pragma once

// Kopia części archiwum GogGui do makiety (próba przejęcia bez dotykania prawdziwego archiwum):
// `archive.json`, rekordy i dzienniki wybranych produktów, ich manifesty i chunki. Źródło tylko czytane. Do
// usunięcia razem z biblioteką przejęcia (ARCHITECTURE §9).

#include "es/srv/gog_adopt/archive_stats.hpp"
#include "es/srv/gog_adopt/goggui_archive.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace es::srv::gog_adopt {

struct CopySelection {
    std::vector<std::string> products;  // konkretne pid; puste = `smallest`
    std::size_t smallest = 0;           // N produktów o najmniejszej sumie chunków (bez pustych)
    std::uint64_t max_bytes = 0;        // limit łącznej sumy przy `smallest`; 0 = bez limitu
};

struct CopyResult {
    std::vector<std::string> products;  // skopiowane
    std::uint64_t manifests = 0;
    FileCount chunks;                  // skopiowane pliki chunków (wspólne raz)
    std::uint64_t chunks_missing = 0;  // w manifeście, bez pliku w źródle
};

// Cel nie może istnieć ani leżeć w źródle; nieznany pid → błąd przed kopiowaniem. Postęp: „manifesty”,
// „kopiowanie”.
[[nodiscard]] ArchiveResult<CopyResult> archive_copy(const GogGuiArchive& source,
                                                     const std::filesystem::path& target,
                                                     const CopySelection& selection,
                                                     const StatsProgress& progress = {});

}  // namespace es::srv::gog_adopt
