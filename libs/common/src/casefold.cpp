#include "es/common/casefold.hpp"

#include "es/common/utf8.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <span>
#include <unordered_set>

namespace es::common {

namespace {

struct FoldEntry {
    char32_t from;
    std::array<char32_t, 3> to;
};

// clang-format off
constexpr FoldEntry kFullTable[] = {
#include "casefold_full_table.inc"
};
constexpr FoldEntry kSimpleTable[] = {
#include "casefold_simple_table.inc"
};
// clang-format on

const FoldEntry* find_entry(std::span<const FoldEntry> table, char32_t cp) noexcept {
    const auto it = std::lower_bound(table.begin(), table.end(), cp,
                                     [](const FoldEntry& e, char32_t v) { return e.from < v; });
    return (it != table.end() && it->from == cp) ? &*it : nullptr;
}

std::u32string fold_with(std::span<const FoldEntry> table, std::u32string_view cps) {
    std::u32string out;
    out.reserve(cps.size());
    for (const char32_t cp : cps) {
        if (cp == 0x131) {
            // U+0131 (ı) nie ma złożenia w CaseFolding.txt (tylko status T), ale $UpCase NTFS zapisuje jego
            // wielką literę jako U+0049 (I), więc `ı.txt` i `I.txt` to ten sam plik na Windows. Dla nazw gier
            // ta sama zasada nie szkodzi (ı i i są wizualnie bliskie). ZAŁOŻENIE DO WERYFIKACJI na prawdziwym
            // NTFS.
            out.push_back(U'i');
            continue;
        }
        const FoldEntry* e = find_entry(table, cp);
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

Result<std::string> fold_utf8_with(std::span<const FoldEntry> table, std::string_view utf8) {
    auto cps = utf8_to_utf32(utf8);
    if (!cps) {
        return std::unexpected(std::move(cps.error()));
    }
    return utf32_to_utf8(fold_with(table, *cps));
}

}  // namespace

std::u32string fold_path(std::u32string_view cps) {
    return fold_with(kSimpleTable, cps);
}

std::u32string fold_name(std::u32string_view cps) {
    return fold_with(kFullTable, cps);
}

Result<std::string> fold_path_utf8(std::string_view utf8) {
    return fold_utf8_with(kSimpleTable, utf8);
}

Result<std::string> fold_name_utf8(std::string_view utf8) {
    return fold_utf8_with(kFullTable, utf8);
}

Result<void> check_no_case_duplicates(std::span<const std::string> paths) {
    std::unordered_set<std::string> seen;
    seen.reserve(paths.size());
    for (const std::string& p : paths) {
        auto folded = fold_path_utf8(p);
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
