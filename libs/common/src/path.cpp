#include "es/common/path.hpp"

#include "es/common/utf8.hpp"

#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

namespace es::common {

namespace {

bool is_forbidden_char(char32_t cp) noexcept {
    if (cp < 0x20 || cp == 0x7F) {
        return true;
    }
    switch (cp) {
        case U':':
        case U'<':
        case U'>':
        case U'"':
        case U'|':
        case U'?':
        case U'*':
            return true;
        default:
            return false;
    }
}

char32_t ascii_lower(char32_t cp) noexcept {
    return (cp >= U'A' && cp <= U'Z') ? cp + (U'a' - U'A') : cp;
}

bool equals_ascii_nocase(std::u32string_view s, std::string_view ascii) noexcept {
    if (s.size() != ascii.size()) {
        return false;
    }
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (ascii_lower(s[i]) != static_cast<char32_t>(ascii[i])) {
            return false;
        }
    }
    return true;
}

// Zarezerwowana nazwa urządzenia Windows: człon przed pierwszą kropką, bez końcowych spacji.
bool is_reserved_device_name(std::u32string_view seg) noexcept {
    const std::size_t dot = seg.find(U'.');
    std::u32string_view stem = (dot == std::u32string_view::npos) ? seg : seg.substr(0, dot);
    while (!stem.empty() && stem.back() == U' ') {
        stem.remove_suffix(1);
    }
    static constexpr std::array<std::string_view, 7> kFixed = {"con",    "prn",     "aux",   "nul",
                                                               "conin$", "conout$", "clock$"};
    for (const std::string_view name : kFixed) {
        if (equals_ascii_nocase(stem, name)) {
            return true;
        }
    }
    // COM0-9 i LPT0-9, także z cyframi w indeksie górnym (U+00B9, U+00B2, U+00B3).
    if (stem.size() == 4) {
        const bool com = equals_ascii_nocase(stem.substr(0, 3), "com");
        const bool lpt = equals_ascii_nocase(stem.substr(0, 3), "lpt");
        const char32_t d = stem[3];
        if ((com || lpt) && ((d >= U'0' && d <= U'9') || d == 0xB9 || d == 0xB2 || d == 0xB3)) {
            return true;
        }
    }
    return false;
}

std::size_t utf16_units(std::u32string_view seg) noexcept {
    std::size_t n = 0;
    for (const char32_t cp : seg) {
        n += (cp >= 0x10000) ? 2 : 1;
    }
    return n;
}

// Dane niezaufane w komunikacie błędu: bajty sterujące (< 0x20, 0x7F, U+0080-U+009F) i niepoprawne UTF-8 jako
// `\xNN`, `\` jako `\\`; przycięcie do ok. 80 bajtów wejścia na granicy punktu kodowego (z `...`).
std::string describe_untrusted(std::string_view s) {
    constexpr std::size_t kLimit = 80;
    constexpr std::string_view kHex = "0123456789abcdef";
    const auto escape = [&](std::string& out, unsigned char b) {
        out += "\\x";
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0Fu]);
    };
    std::string out;
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b = static_cast<unsigned char>(s[i]);
        std::size_t len = 1;
        if (b >= 0xF0) {
            len = 4;
        } else if (b >= 0xE0) {
            len = 3;
        } else if (b >= 0xC0) {
            len = 2;
        }
        if (i + len > kLimit) {
            out += "...";
            return out;
        }
        const bool valid = b < 0x80 || (b >= 0xC2 && i + len <= s.size() && is_valid_utf8(s.substr(i, len)));
        if (!valid) {
            escape(out, b);
            ++i;
            continue;
        }
        const bool c1 = len == 2 && b == 0xC2 && static_cast<unsigned char>(s[i + 1]) < 0xA0;
        if (b < 0x20 || b == 0x7F || c1) {
            for (std::size_t k = 0; k < len; ++k) {
                escape(out, static_cast<unsigned char>(s[i + k]));
            }
        } else if (b == '\\') {
            out += "\\\\";
        } else {
            out.append(s.substr(i, len));
        }
        i += len;
    }
    return out;
}

Result<void> check_segment(std::u32string_view seg, std::string_view whole) {
    const auto bad = [&](std::string_view why) {
        return fail(Errc::invalid_path,
                    std::string(why) + " w ścieżce \"" + describe_untrusted(whole) + "\"");
    };
    if (seg.empty()) {
        return bad("pusty segment (ścieżka bezwzględna, UNC albo podwójny separator)");
    }
    if (seg == U"." || seg == U"..") {
        return bad("segment . lub ..");
    }
    if (utf16_units(seg) > kMaxPathSegmentUnits) {
        return bad("segment dłuższy niż 255 jednostek UTF-16");
    }
    for (const char32_t cp : seg) {
        if (is_forbidden_char(cp)) {
            return bad("niedozwolony znak");
        }
    }
    if (seg.back() == U'.' || seg.back() == U' ') {
        return bad("segment kończy się kropką lub spacją");
    }
    if (is_reserved_device_name(seg)) {
        return bad("zarezerwowana nazwa urządzenia Windows");
    }
    return {};
}

}  // namespace

Result<std::string> safe_rel(std::string_view rel_utf8) {
    if (rel_utf8.empty()) {
        return fail(Errc::invalid_path, "pusta ścieżka");
    }
    if (rel_utf8.size() > kMaxRelPathBytes) {
        return fail(Errc::invalid_path, "ścieżka dłuższa niż 1024 bajty UTF-8");
    }
    auto cps = utf8_to_utf32(rel_utf8);
    if (!cps) {
        return fail(Errc::invalid_path, "niepoprawne UTF-8 w ścieżce");
    }

    std::string out;
    out.reserve(rel_utf8.size());
    std::size_t start = 0;
    const std::u32string_view all = *cps;
    for (std::size_t i = 0; i <= all.size(); ++i) {
        if (i == all.size() || all[i] == U'/' || all[i] == U'\\') {
            const std::u32string_view seg = all.substr(start, i - start);
            if (auto ok = check_segment(seg, rel_utf8); !ok) {
                return std::unexpected(std::move(ok.error()));
            }
            if (!out.empty()) {
                out.push_back('/');
            }
            out += utf32_to_utf8(seg);
            start = i + 1;
        }
    }
    return out;
}

std::string utf8_of(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return {u.begin(), u.end()};
}

std::filesystem::path path_of(std::string_view utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

Result<std::filesystem::path> safe_join(const std::filesystem::path& root, std::string_view rel_utf8) {
    if (root.empty()) {
        return fail(Errc::invalid_argument, "pusty katalog bazowy");
    }
    auto rel = safe_rel(rel_utf8);
    if (!rel) {
        return std::unexpected(std::move(rel.error()));
    }
    std::filesystem::path joined = root / path_of(*rel);

    // Obrona dodatkowa: wynik musi leżeć leksykalnie pod `root`. Tylko tekst ścieżki (SEC-001): junction ani
    // dowiązania nie są tu widoczne; operacje na plikach gier sprawdzają je osobno (`no_reparse`, R4-07).
    const std::filesystem::path back = joined.lexically_relative(root);
    if (back.empty() || *back.begin() == "..") {
        return fail(Errc::invalid_path, "wynik poza katalogiem bazowym");
    }
    return joined;
}

}  // namespace es::common
