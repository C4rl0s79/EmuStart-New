#include "es/common/utf8.hpp"

#include <cstddef>
#include <cstdint>

namespace es::common {

namespace {

constexpr char32_t kReplacement = 0xFFFD;

bool is_scalar(char32_t cp) noexcept {
    return cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
}

// Dekoduje jeden punkt kodowy od `pos`. Zwraca false przy błędzie; inaczej ustawia `cp` i przesuwa `pos`.
bool decode_one(std::string_view s, std::size_t& pos, char32_t& cp) noexcept {
    const auto b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) {
        cp = b0;
        ++pos;
        return true;
    }
    std::size_t len = 0;
    char32_t min = 0;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        len = 2;
        cp = b0 & 0x1Fu;
        min = 0x80;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
        len = 3;
        cp = b0 & 0x0Fu;
        min = 0x800;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        len = 4;
        cp = b0 & 0x07u;
        min = 0x10000;
    } else {
        return false;
    }
    if (s.size() - pos < len) {
        return false;
    }
    for (std::size_t i = 1; i < len; ++i) {
        const auto b = static_cast<unsigned char>(s[pos + i]);
        if ((b & 0xC0u) != 0x80u) {
            return false;
        }
        cp = (cp << 6) | (b & 0x3Fu);
    }
    if (cp < min || !is_scalar(cp)) {
        return false;
    }
    pos += len;
    return true;
}

void append_utf8(std::string& out, char32_t cp) {
    if (!is_scalar(cp)) {
        cp = kReplacement;
    }
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

}  // namespace

bool is_valid_utf8(std::string_view s) noexcept {
    std::size_t pos = 0;
    char32_t cp = 0;
    while (pos < s.size()) {
        if (!decode_one(s, pos, cp)) {
            return false;
        }
    }
    return true;
}

Result<std::u32string> utf8_to_utf32(std::string_view s) {
    std::u32string out;
    out.reserve(s.size());
    std::size_t pos = 0;
    while (pos < s.size()) {
        char32_t cp = 0;
        if (!decode_one(s, pos, cp)) {
            return fail(Errc::invalid_utf8, "nieprawidłowe UTF-8 na bajcie " + std::to_string(pos));
        }
        out.push_back(cp);
    }
    return out;
}

Result<std::u16string> utf8_to_utf16(std::string_view s) {
    auto cps = utf8_to_utf32(s);
    if (!cps) {
        return std::unexpected(std::move(cps.error()));
    }
    std::u16string out;
    out.reserve(cps->size());
    for (const char32_t cp : *cps) {
        if (cp >= 0x10000) {
            const char32_t v = cp - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

Result<std::string> utf16_to_utf8(std::u16string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char32_t u = s[i];
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= s.size() || s[i + 1] < 0xDC00 || s[i + 1] > 0xDFFF) {
                return fail(Errc::invalid_utf8, "niesparowany surogat UTF-16");
            }
            const char32_t lo = s[i + 1];
            append_utf8(out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
            ++i;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            return fail(Errc::invalid_utf8, "niesparowany surogat UTF-16");
        } else {
            append_utf8(out, u);
        }
    }
    return out;
}

std::string utf32_to_utf8(std::u32string_view cps) {
    std::string out;
    out.reserve(cps.size());
    for (const char32_t cp : cps) {
        append_utf8(out, cp);
    }
    return out;
}

}  // namespace es::common
