#include "es/common/casefold.hpp"

#include "es/common/utf8.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <unordered_set>

namespace es::common {

namespace {

struct FoldEntry {
    char32_t from;
    std::array<char32_t, 3> to;
};

// clang-format off
constexpr FoldEntry kFoldTable[] = {
#include "casefold_table.inc"
};
// clang-format on

const FoldEntry* find_entry(char32_t cp) noexcept {
    const auto* const first = std::begin(kFoldTable);
    const auto* const last = std::end(kFoldTable);
    const auto* it =
        std::lower_bound(first, last, cp, [](const FoldEntry& e, char32_t v) { return e.from < v; });
    return (it != last && it->from == cp) ? it : nullptr;
}

}  // namespace

std::u32string fold(std::u32string_view cps) {
    std::u32string out;
    out.reserve(cps.size());
    for (const char32_t cp : cps) {
        if (cp == 0x131) {
            // U+0131 (ı, i bez kropki) nie ma złożenia w CaseFolding.txt (status T), ale tablica $UpCase w
            // NTFS zapisuje wielką literę U+0131 jako U+0049 (I), więc `ı.txt` i `I.txt` to ten sam plik na
            // Windows. ZAŁOŻENIE DO WERYFIKACJI na prawdziwym woluminie NTFS (CreateFileW dla obu nazw); do
            // tego czasu wolimy zgłosić fałszywy duplikat niż przepuścić kolizję.
            out.push_back(U'i');
            continue;
        }
        const FoldEntry* e = find_entry(cp);
        if (e == nullptr) {
            out.push_back(cp);
            continue;
        }
        for (const char32_t t : e->to) {
            if (t != 0) {
                out.push_back(t);
            }
        }
    }
    return out;
}

Result<std::string> fold_utf8(std::string_view utf8) {
    auto cps = utf8_to_utf32(utf8);
    if (!cps) {
        return std::unexpected(std::move(cps.error()));
    }
    return utf32_to_utf8(fold(*cps));
}

Result<void> check_no_case_duplicates(std::span<const std::string> paths) {
    std::unordered_set<std::string> seen;
    seen.reserve(paths.size());
    for (const std::string& p : paths) {
        auto folded = fold_utf8(p);
        if (!folded) {
            return std::unexpected(std::move(folded.error()));
        }
        if (!seen.insert(std::move(*folded)).second) {
            return fail(Errc::duplicate_path, "ścieżka powtarza się po złożeniu wielkości liter: " + p);
        }
    }
    return {};
}

}  // namespace es::common
