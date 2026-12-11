// es-gog-archive-copy <źródło _depots> <cel _depots> (--smallest N [--max-gb G] | <pid>...): kopia części
// archiwum GogGui do makiety. Źródło tylko czytane. Do usunięcia razem z biblioteką przejęcia.

#include "es/srv/gog_adopt/archive_copy.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>

namespace {

using Clock = std::chrono::steady_clock;

int usage() {
    (void)std::fputs(
        "użycie: es-gog-archive-copy <źródło _depots> <cel _depots> (--smallest N [--max-gb G] | <pid>...)\n",
        stderr);
    return 2;
}

std::string narrow(const wchar_t* w) {
    std::string out;
    for (; *w != L'\0'; ++w) {  // NOLINT(*-pointer-arithmetic)
        out.push_back(*w < 0x80 ? static_cast<char>(*w) : '?');
    }
    return out;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 4) {
        return usage();
    }
    es::srv::gog_adopt::CopySelection sel;
    for (int i = 3; i < argc; ++i) {
        const std::wstring a = argv[i];  // NOLINT(*-pointer-arithmetic)
        try {
            if (a == L"--smallest" && i + 1 < argc) {
                sel.smallest = std::stoul(argv[++i]);  // NOLINT(*-pointer-arithmetic)
            } else if (a == L"--max-gb" && i + 1 < argc) {
                sel.max_bytes =
                    static_cast<std::uint64_t>(std::stod(argv[++i]) *  // NOLINT(*-pointer-arithmetic)
                                               1024.0 * 1024.0 * 1024.0);
            } else {
                sel.products.push_back(narrow(argv[i]));  // NOLINT(*-pointer-arithmetic)
            }
        } catch (const std::exception&) {
            return usage();
        }
    }
    if (sel.products.empty() == (sel.smallest == 0)) {
        return usage();
    }
    if (sel.smallest != 0 && sel.max_bytes == 0) {
        sel.max_bytes = 2ULL * 1024 * 1024 * 1024;  // makieta na małym dysku
    }
    auto source = es::srv::gog_adopt::GogGuiArchive::open(argv[1]);  // NOLINT(*-pointer-arithmetic)
    if (!source) {
        (void)std::fprintf(stderr, "nie da się otworzyć archiwum: %s\n", source.error().message.c_str());
        return 1;
    }
    std::string phase;
    auto phase_start = Clock::now();
    auto last = phase_start - std::chrono::seconds(1);
    auto r = es::srv::gog_adopt::archive_copy(
        *source, argv[2], sel, [&](std::string_view p, std::uint64_t done, std::uint64_t total) {  // NOLINT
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
                eta =
                    std::to_string(static_cast<long long>(
                        secs / static_cast<double>(done) * static_cast<double>(total - done) / 60.0 + 1.0)) +
                    " min";
            }
            (void)std::fprintf(stderr, "\r%-10s %llu z %llu, zostało ok. %s        ", phase.c_str(),
                               static_cast<unsigned long long>(done), static_cast<unsigned long long>(total),
                               eta.c_str());
        });
    (void)std::fputs("\n", stderr);
    if (!r) {
        (void)std::fprintf(stderr, "błąd: %s\n", r.error().message.c_str());
        return 1;
    }
    std::printf("Skopiowane produkty: %zu\n", r->products.size());
    for (const auto& pid : r->products) {
        std::printf("  %s\n", pid.c_str());
    }
    std::printf("Manifesty: %llu; chunki: %llu (%.2f GB); brakujące w źródle: %llu\n",
                static_cast<unsigned long long>(r->manifests),
                static_cast<unsigned long long>(r->chunks.files),
                static_cast<double>(r->chunks.bytes) / (1024.0 * 1024.0 * 1024.0),
                static_cast<unsigned long long>(r->chunks_missing));
    return 0;
}
