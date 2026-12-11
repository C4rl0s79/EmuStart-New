// es-gog-archive-stats <katalog _depots>: pomiar archiwum GogGui samym odczytem (sieroty starszych buildów).
// Niczego nie zapisuje; Ctrl+C przerywa bez skutków. Do usunięcia razem z biblioteką przejęcia.

#include "es/srv/gog_adopt/archive_stats.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>

namespace {

using es::srv::gog_adopt::FileCount;
using Clock = std::chrono::steady_clock;

void line(const char* label, const FileCount& c) {
    std::printf("  %-28s %12llu plików  %10.1f GB\n", label, static_cast<unsigned long long>(c.files),
                static_cast<double>(c.bytes) / (1024.0 * 1024.0 * 1024.0));
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc != 2) {
        (void)std::fputs("użycie: es-gog-archive-stats <katalog _depots archiwum GogGui>\n", stderr);
        return 2;
    }
    auto archive = es::srv::gog_adopt::GogGuiArchive::open(argv[1]);
    if (!archive) {
        (void)std::fprintf(stderr, "nie da się otworzyć archiwum: %s\n", archive.error().message.c_str());
        return 1;
    }
    const auto start = Clock::now();
    auto phase_start = start;
    std::string phase;
    auto last = start - std::chrono::seconds(1);
    auto stats = es::srv::gog_adopt::archive_stats(*archive, [&](std::string_view p, std::uint64_t done,
                                                                 std::uint64_t total) {
        const auto now = Clock::now();
        if (p != phase) {
            phase = p;
            phase_start = now;
        } else if (now - last < std::chrono::seconds(1) && done != total) {
            return;
        }
        last = now;
        std::string eta = "—";
        const double secs = std::chrono::duration<double>(now - phase_start).count();
        if (done > 0 && total > done && secs >= 5.0) {
            eta = std::to_string(static_cast<long long>(
                      secs / static_cast<double>(done) * static_cast<double>(total - done) / 60.0 + 1.0)) +
                  " min";
        }
        (void)std::fprintf(stderr, "\r%-10s %llu z %llu, zostało ok. %s        ", phase.c_str(),
                           static_cast<unsigned long long>(done), static_cast<unsigned long long>(total),
                           eta.c_str());
    });
    (void)std::fputs("\n", stderr);
    if (!stats) {
        (void)std::fprintf(stderr, "błąd: %s\n", stats.error().message.c_str());
        return 1;
    }
    const auto& s = *stats;
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    std::printf("Produkty z kompletnym buildem: %llu\n", u(s.products));
    std::printf(
        "Buildy: %llu kompletne, %llu niekompletne, %llu starszych niż bieżący; odrzucone rekordy: %llu\n",
        u(s.builds_complete), u(s.builds_incomplete), u(s.older_builds), u(s.rejected));
    std::printf("Manifesty: %llu przeczytane, %llu brak pliku, %llu błędne\n", u(s.manifests),
                u(s.manifests_missing), u(s.manifests_bad));
    std::puts("Chunki:");
    line("razem", s.total);
    line("bieżące buildy", s.live);
    line("tylko starsze buildy", s.old_only);
    line("niczyje", s.unreferenced);
    std::printf("  brakujące chunki bieżących buildów: %llu\n", u(s.live_missing));
    std::printf("Czas: %lld s\n",
                static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start).count()));
    std::puts(
        "Uwaga: bieżący = najnowszy kompletny build w archiwum. Jeśli GOG ma dziś nowszy, po przejęciu i\n"
        "pobraniu sierot będzie więcej.");
    return 0;
}
