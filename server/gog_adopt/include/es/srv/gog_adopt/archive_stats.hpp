#pragma once

// Pomiar archiwum GogGui samym odczytem (przed decyzją o sierotach starszych buildów): które chunki należą do
// bieżącego buildu produktu, a które tylko do starszych. Bieżący = najnowszy kompletny build w archiwum.
// Do usunięcia razem z biblioteką przejęcia (ARCHITECTURE §9).

#include "es/srv/gog_adopt/goggui_archive.hpp"

#include <cstdint>
#include <functional>
#include <string_view>

namespace es::srv::gog_adopt {

struct FileCount {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
};

struct ArchiveStats {
    std::uint64_t products = 0;  // z co najmniej jednym kompletnym buildem
    std::uint64_t builds_complete = 0;
    std::uint64_t builds_incomplete = 0;
    std::uint64_t older_builds = 0;       // rekordy inne niż bieżący (kompletne i niekompletne)
    std::uint64_t rejected = 0;           // rekordy odrzucone przez skan
    std::uint64_t manifests = 0;          // przeczytane (różne)
    std::uint64_t manifests_missing = 0;  // brak pliku manifestu
    std::uint64_t manifests_bad = 0;      // błąd odczytu albo formatu
    FileCount total;                      // pliki w `chunks/`
    FileCount live;                       // w manifestach bieżących buildów
    FileCount old_only;                   // tylko w starszych buildach
    FileCount unreferenced;               // w żadnym rekordzie
    std::uint64_t live_missing = 0;       // chunki bieżących buildów bez pliku
};

// Postęp: faza („rekordy”, „manifesty”, „chunki”), zrobione, razem.
using StatsProgress = std::function<void(std::string_view phase, std::uint64_t done, std::uint64_t total)>;

[[nodiscard]] ArchiveResult<ArchiveStats> archive_stats(const GogGuiArchive& archive,
                                                        const StatsProgress& progress = {});

}  // namespace es::srv::gog_adopt
