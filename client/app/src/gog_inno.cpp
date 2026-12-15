#include "es/cli/app/gog_inno.hpp"

#include "es/common/path.hpp"

#include <lzma.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <tuple>

namespace es::cli::app {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kLdrId{"rDlPtS\xcd\xe6\xd7\x7b\x0b\x2a", 12};
constexpr std::string_view kData = "Inno Setup Setup Data (5.5.0) (u)";
constexpr std::size_t kScan = std::size_t{8} * 1024U * 1024U;

std::unexpected<ClientError> fail(std::string message) {
    return std::unexpected(ClientError{ClientErrc::protocol, "nagłówek Inno: " + std::move(message)});
}

std::uint32_t u32(std::string_view b, std::size_t pos) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + pos, 4);  // NOLINT(*-pointer-arith*): długość sprawdzona przez wywołującego
    return v;
}

std::uint32_t crc(std::string_view b) {
    return static_cast<std::uint32_t>(
        crc32(0, reinterpret_cast<const Bytef*>(b.data()),  // NOLINT(*-reinterpret-cast)
              static_cast<uInt>(b.size())));
}

std::optional<std::string> unlzma(std::string_view raw) {
    if (raw.size() < 5) {
        return std::nullopt;
    }
    const auto p0 = static_cast<unsigned char>(raw[0]);
    lzma_options_lzma opt;
    if (lzma_lzma_preset(&opt, LZMA_PRESET_DEFAULT)) {  // pola, których dekoder nie czyta
        return std::nullopt;
    }
    // Słownik z pliku: nie większy niż wynik (`kMaxInnoHeader`), bo liblzma alokuje go od razu (5c-35e).
    opt.dict_size = std::clamp<std::uint32_t>(u32(raw, 1), LZMA_DICT_SIZE_MIN,
                                              static_cast<std::uint32_t>(kMaxInnoHeader));
    opt.lc = p0 % 9;
    opt.lp = (p0 / 9) % 5;
    opt.pb = p0 / 45;
    const std::array<lzma_filter, 2> filters{{{LZMA_FILTER_LZMA1, &opt}, {LZMA_VLI_UNKNOWN, nullptr}}};
    lzma_stream s = LZMA_STREAM_INIT;
    if (lzma_raw_decoder(&s, filters.data()) != LZMA_OK) {
        return std::nullopt;
    }
    std::string out;
    std::array<std::uint8_t, std::size_t{64} * 1024U> buf{};
    s.next_in =
        reinterpret_cast<const std::uint8_t*>(raw.data() + 5);  // NOLINT(*-reinterpret-cast,*-pointer-arith*)
    s.avail_in = raw.size() - 5;
    bool ok = true;
    for (;;) {
        s.next_out = buf.data();
        s.avail_out = buf.size();
        const lzma_ret r = lzma_code(&s, LZMA_RUN);
        out.append(reinterpret_cast<const char*>(buf.data()),  // NOLINT(*-reinterpret-cast)
                   buf.size() - s.avail_out);
        if (r == LZMA_STREAM_END || (r == LZMA_OK && s.avail_in == 0 && s.avail_out != 0)) {
            break;  // strumień bez znacznika końca: koniec danych wejściowych
        }
        if (r != LZMA_OK || out.size() > kMaxInnoHeader) {
            ok = false;
            break;
        }
    }
    lzma_end(&s);
    return ok ? std::optional<std::string>(std::move(out)) : std::nullopt;
}

// Napis Inno: długość (i32, bajty UTF-16LE) + dane; nullopt — to nie napis.
std::optional<std::string_view> string_at(std::string_view b, std::size_t& pos, bool text = true) {
    if (pos + 4 > b.size()) {
        return std::nullopt;
    }
    const std::uint32_t n = u32(b, pos);
    if ((text && n % 2 != 0) || n > b.size() - pos - 4) {
        return std::nullopt;
    }
    const std::string_view s = b.substr(pos + 4, n);
    pos += 4 + n;
    return s;
}

std::string utf8(std::string_view utf16) {
    std::wstring w(utf16.size() / 2, L'\0');
    std::memcpy(w.data(), utf16.data(), w.size() * 2);
    // Surogat bez pary → U+FFFD: konwersja ścieżki rzuciłaby wyjątek (5c-35e).
    for (std::size_t i = 0; i < w.size(); ++i) {
        const bool high = w[i] >= 0xD800 && w[i] <= 0xDBFF;
        if (high && i + 1 < w.size() && w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
            ++i;
        } else if (high || (w[i] >= 0xDC00 && w[i] <= 0xDFFF)) {
            w[i] = 0xFFFD;
        }
    }
    return common::utf8_of(fs::path(w));
}

std::optional<InnoReg> entry_at(std::string_view b, std::size_t pos) {
    std::array<std::string_view, 9> v;
    for (std::size_t k = 0; k < v.size(); ++k) {
        const auto t = string_at(b, pos, k != 2);  // dane: `REG_BINARY` bywa nieparzystej długości
        if (!t) {
            return std::nullopt;
        }
        v.at(k) = *t;
    }
    pos += 20;  // MinVersion, OnlyBelowVersion
    if (pos + 7 > b.size()) {
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, 4> kHives = {"HKCR", "HKCU", "HKLM", "HKU"};
    static constexpr std::array<std::string_view, 7> kTypes = {
        "", "string", "expandstring", "dword", "binary", "multistring", "qword"};
    const std::uint32_t hive = u32(b, pos) & 0x7FFF'FFFFU;
    const auto type = static_cast<unsigned char>(b[pos + 6]);
    if (hive >= kHives.size() || type >= kTypes.size()) {
        return std::nullopt;
    }
    InnoReg e{.root = std::string(kHives.at(hive)),
              .subkey = utf8(v[0]),
              .name = utf8(v[1]),
              .type = std::string(kTypes.at(type)),
              .tasks = utf8(v[4]),
              .languages = utf8(v[5]),
              .check = utf8(v[6])};
    e.data = e.type == "binary" ? std::string(v[2]) : utf8(v[2]);
    return e;
}

}  // namespace

ClientResult<std::string> inno_header(const fs::path& exe) {
    std::ifstream in(exe, std::ios::binary);
    if (!in) {
        return fail("brak pliku");
    }
    std::string head(kScan, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    const std::size_t m = head.find(kLdrId);
    if (m == std::string::npos || m + kLdrId.size() + 32 > head.size()) {
        return fail("brak tabeli SetupLdr");
    }
    const std::uint32_t off0 = u32(head, m + kLdrId.size() + 20);
    in.clear();
    in.seekg(off0);
    std::string top(64 + 9, '\0');
    in.read(top.data(), static_cast<std::streamsize>(top.size()));
    if (in.gcount() != static_cast<std::streamsize>(top.size()) || !top.starts_with(kData)) {
        return fail("nieobsługiwana wersja danych");
    }
    if (crc(std::string_view(top).substr(68, 5)) != u32(top, 64)) {
        return fail("zły CRC nagłówka bloku");
    }
    const std::uint32_t stored = u32(top, 68);
    const bool compressed = top[72] != 0;
    if (stored > kMaxInnoHeader) {
        return fail("za duży");
    }
    std::string block(stored, '\0');
    in.read(block.data(), static_cast<std::streamsize>(block.size()));
    if (in.gcount() != static_cast<std::streamsize>(block.size())) {
        return fail("ucięty plik");
    }
    std::string raw;
    for (std::size_t pos = 0; pos < block.size();) {
        if (block.size() - pos <= 4) {
            return fail("ucięty kawałek");
        }
        const std::size_t n = std::min<std::size_t>(4096, block.size() - pos - 4);
        const std::string_view chunk = std::string_view(block).substr(pos + 4, n);
        if (crc(chunk) != u32(block, pos)) {
            return fail("zły CRC danych");
        }
        raw += chunk;
        pos += 4 + n;
    }
    if (!compressed) {
        return raw;
    }
    auto out = unlzma(raw);
    if (!out) {
        return fail("błąd LZMA");
    }
    return std::move(*out);
}

std::vector<InnoReg> inno_registry(std::string_view header) {
    static constexpr std::string_view kSoftware = "software\\";
    std::vector<InnoReg> out;
    std::set<std::tuple<std::string, std::string, std::string, std::string>> seen;
    const auto low = [](std::string s) {
        std::ranges::transform(s, s.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::size_t need = kSoftware.size() * 2;
    for (std::size_t i = 4; i + need <= header.size(); ++i) {
        bool match = true;
        for (std::size_t k = 0; k < kSoftware.size() && match; ++k) {
            const auto c = static_cast<unsigned char>(header[i + 2 * k]);
            match = header[i + 2 * k + 1] == '\0' && std::tolower(c) == kSoftware[k];
        }
        if (!match) {
            continue;
        }
        auto e = entry_at(header, i - 4);
        if (!e) {
            continue;
        }
        if (seen.emplace(e->root, low(e->subkey), low(e->name), e->data).second) {
            out.push_back(std::move(*e));
        }
    }
    return out;
}

}  // namespace es::cli::app
