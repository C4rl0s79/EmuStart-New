// Nagłówek Inno `galaxy_*.exe` (5c-35d): syntetyczny instalator (z LZMA1 i bez), filtr wpisów jak NXT
// `game_registry`.
#include "es/cli/app/gog_inno.hpp"

#include <catch2/catch_test_macros.hpp>
#include <lzma.h>
#include <zlib.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>

using namespace es::cli::app;
namespace fs = std::filesystem;

namespace {

void put32(std::string& b, std::uint32_t v) {
    b.append(reinterpret_cast<const char*>(&v), 4);  // NOLINT(*-reinterpret-cast)
}

std::uint32_t crc(std::string_view b) {
    return static_cast<std::uint32_t>(
        crc32(0, reinterpret_cast<const Bytef*>(b.data()),  // NOLINT(*-reinterpret-cast)
              static_cast<uInt>(b.size())));
}

void put_str(std::string& b, std::string_view ascii) {
    put32(b, static_cast<std::uint32_t>(ascii.size() * 2));
    for (const char c : ascii) {
        b += c;
        b += '\0';
    }
}

void put_raw(std::string& b, std::string_view bytes) {
    put32(b, static_cast<std::uint32_t>(bytes.size()));
    b += bytes;
}

// Wpis [Registry]: klucz, nazwa, dane, Components, Tasks, Languages, Check, AfterInstall, BeforeInstall,
// 2 × 10 B wersji, gałąź, uprawnienia, typ.
std::string entry(std::uint32_t hive, std::uint8_t type, std::string_view key, std::string_view name,
                  std::string_view data, std::string_view check = "", std::string_view tasks = "",
                  std::string_view langs = "", bool raw_data = false) {
    std::string b;
    put_str(b, key);
    put_str(b, name);
    raw_data ? put_raw(b, data) : put_str(b, data);
    put_str(b, "");
    put_str(b, tasks);
    put_str(b, langs);
    put_str(b, check);
    put_str(b, "");
    put_str(b, "");
    b.append(20, '\0');
    put32(b, hive | 0x8000'0000U);
    b.append(2, '\0');
    b += static_cast<char>(type);
    b.append(9, '\0');  // dalsze pola wpisu
    return b;
}

std::string lzma1(std::string_view in) {
    lzma_options_lzma opt{};
    REQUIRE_FALSE(lzma_lzma_preset(&opt, 6));
    const std::array<lzma_filter, 2> filters{{{LZMA_FILTER_LZMA1, &opt}, {LZMA_VLI_UNKNOWN, nullptr}}};
    lzma_stream s = LZMA_STREAM_INIT;
    REQUIRE(lzma_raw_encoder(&s, filters.data()) == LZMA_OK);
    std::string out(in.size() + 1024, '\0');
    s.next_in = reinterpret_cast<const std::uint8_t*>(in.data());  // NOLINT(*-reinterpret-cast)
    s.avail_in = in.size();
    s.next_out = reinterpret_cast<std::uint8_t*>(out.data());  // NOLINT(*-reinterpret-cast)
    s.avail_out = out.size();
    REQUIRE(lzma_code(&s, LZMA_FINISH) == LZMA_STREAM_END);
    out.resize(out.size() - s.avail_out);
    lzma_end(&s);
    std::string props(1, static_cast<char>((opt.pb * 5 + opt.lp) * 9 + opt.lc));
    put32(props, opt.dict_size);
    return props + out;
}

// Plik jak instalator: kod, tabela SetupLdr, `setup.0` (64 B wersji, blok z CRC i kawałkami po 4096 B).
fs::path installer(const std::string& header, bool compressed, std::uint32_t dict = 0) {
    std::string raw = compressed ? lzma1(header) : header;
    if (dict != 0) {  // słownik z nagłówka podmieniony (5c-35e)
        std::memcpy(&raw[1], &dict, 4);
    }
    std::string block;
    for (std::size_t i = 0; i < raw.size(); i += 4096) {
        const std::string_view c = std::string_view(raw).substr(i, 4096);
        put32(block, crc(c));
        block += c;
    }
    std::string top(64, '\0');
    std::memcpy(top.data(), "Inno Setup Setup Data (5.5.0) (u)", 33);
    std::string hdr;
    put32(hdr, static_cast<std::uint32_t>(block.size()));
    hdr += static_cast<char>(compressed ? 1 : 0);
    put32(top, crc(hdr));
    top += hdr;
    std::string exe(5000, 'M');
    const std::uint32_t off0 = 6000;
    exe += std::string("rDlPtS\xcd\xe6\xd7\x7b\x0b\x2a", 12);
    for (std::uint32_t i = 0; i < 8; ++i) {
        put32(exe, i == 5 ? off0 : 0);
    }
    exe.resize(off0, '\0');
    exe += top + block;
    const fs::path p = fs::temp_directory_path() / ((compressed ? "es-inno-lzma-" : "es-inno-raw-") +
                                                    std::to_string(std::random_device{}()) + ".exe");
    std::ofstream(p, std::ios::binary) << exe;
    return p;
}

const std::string kKey = R"(SOFTWARE\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers)";

}  // namespace

TEST_CASE("GOG galaxy 5c-35d: wpisy rejestru z naglowka Inno (bez uruchamiania)", "[fast][client][gog]") {
    std::string header(3000, 'x');
    header += entry(1, 1, kKey, R"({app}\game.exe)", "HIGHDPIAWARE RUNASADMIN");
    header += entry(2, 1, kKey, R"({app}\game.exe)", "HIGHDPIAWARE RUNASADMIN", "Is32bit");
    header += entry(2, 3, R"(SOFTWARE\Studio\Gra)", "Install Type", "$3");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Path", "{app}");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "CDPath", "{drive:{app}}");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "GUID", "{{7C503E58-B2BC-11D5-978A-0050BA84F5F7}");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Uninstall", "{uninstallexe}");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Src", "{code:RemoveBackslash|{app}}");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Old", "x", "IsWinXP AND Is32bit");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Lang", "de", "", "", "german");
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Icon", "x", "", "desktopicon");
    header += entry(2, 1, R"(SOFTWARE\GOG.com\Games\1)", "EXE", R"({app}\game.exe)");
    header +=
        entry(1, 4, R"(Software\Studio\Gra)", "Bin", std::string("\x01\x00\xff\x7f", 4), "", "", "", true);
    header += entry(2, 0, R"(SOFTWARE\Studio)", "", "");
    header += entry(2, 3, R"(SOFTWARE\Studio\Gra)", "Install Type", "$3");  // powtórzenie
    header += std::string(5000, 'y');

    for (const bool compressed : {false, true}) {
        const fs::path exe = installer(header, compressed);
        const auto h = inno_header(exe);
        REQUIRE(h.has_value());
        CHECK(*h == header);
        const auto entries = inno_registry(*h);
        CHECK(entries.size() == 14);
        fs::remove(exe);
    }
    const auto entries = inno_registry(header);

    ScriptFolders f;
    f.app = R"(D:\Gry\Gra)";
    const auto steps = galaxy_steps(entries, f, "1", "pl");
    std::vector<RegValue> regs;
    std::size_t skipped = 0;
    for (const ScriptStep& s : steps) {
        if (s.kind == ScriptStep::Kind::registry) {
            regs.push_back(s.reg);
        } else {
            ++skipped;
        }
    }
    REQUIRE(regs.size() == 6);
    CHECK(regs[0].hive == RegHive::hkcu);
    CHECK(regs[0].name == R"(D:\Gry\Gra\game.exe)");
    CHECK(regs[0].data == "HIGHDPIAWARE");  // RUNASADMIN pominięte (decyzja 2026-12-15)
    CHECK(check_reg_value(regs[0]));
    CHECK(regs[1].type == RegType::dword);
    CHECK(regs[1].data == "3");
    CHECK(regs[2].data == R"(D:\Gry\Gra)");
    CHECK(regs[3].data == "D:");                                      // {drive:{app}}
    CHECK(regs[4].data == "{7C503E58-B2BC-11D5-978A-0050BA84F5F7}");  // {{ = nawias
    CHECK(regs[5].type == RegType::binary);
    CHECK(regs[5].data == std::string("\x01\x00\xff\x7f", 4));
    CHECK(skipped == 3);  // RUNASADMIN, {uninstallexe}, {code:…}

    // Inny instalator: nie Inno, zły CRC.
    const fs::path bad =
        fs::temp_directory_path() / ("es-inno-bad-" + std::to_string(std::random_device{}()) + ".exe");
    std::ofstream(bad, std::ios::binary) << std::string(10000, 'M');
    CHECK_FALSE(inno_header(bad).has_value());
    std::string broken = header;
    const fs::path exe = installer(header, false);
    {
        std::fstream io(exe, std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(6000 + 64 + 9 + 4 + 100);
        io.put('!');
    }
    CHECK_FALSE(inno_header(exe).has_value());
    fs::remove(exe);
    fs::remove(bad);
}

// Ręcznie: ES_GALAXY_DIR = katalog z plikami galaxy_*.exe (porównanie z EmustartNXT `goginno.game_registry`).
TEST_CASE("GOG galaxy 5c-35e: slownik LZMA z pliku ograniczony, surogat bez pary bez wyjatku",
          "[fast][client][gog]") {
    std::string header(3000, 'x');
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Zly", std::string("A\0\0\xD8", 4), "", "", "", true);
    header += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Path", "{app}");
    const fs::path p = installer(header, true, 0xFFFF'FFFFU);
    const auto h = inno_header(p);
    REQUIRE(h.has_value());
    const auto regs = inno_registry(*h);
    REQUIRE(regs.size() == 2);
    CHECK(regs[0].data == "A\xEF\xBF\xBD");
    CHECK(regs[1].data == "{app}");
    fs::remove(p);

    // Binarne dane nieparzystej długości, zły wpis `Layers`, zbyt głębokie `{drive:…}`.
    std::string more(3000, 'x');
    more += entry(1, 4, R"(Software\Studio\Gra)", "Bin3", std::string("\x01\x02\x03", 3), "", "", "", true);
    more += entry(2, 1, kKey, R"({app}\readme.txt)", "WIN98");
    std::string deep = "{app}";
    for (int k = 0; k < 12; ++k) {
        deep = "{drive:" + deep + "}";
    }
    more += entry(2, 1, R"(SOFTWARE\Studio\Gra)", "Deep", deep);
    const auto found = inno_registry(more);
    REQUIRE(found.size() == 3);
    CHECK(found[0].data == std::string("\x01\x02\x03", 3));
    ScriptFolders f;
    f.app = R"(D:\Gry\Gra)";
    std::size_t written = 0;
    for (const ScriptStep& st : galaxy_steps(found, f, "1", "pl")) {
        written += st.kind == ScriptStep::Kind::registry ? 1U : 0U;
    }
    CHECK(written ==
          1);  // tylko Bin3: `readme.txt` nie jest programem, `Deep` przekracza limit zagnieżdżenia
}

TEST_CASE("GOG galaxy: prawdziwe instalatory z katalogu ES_GALAXY_DIR", "[.][manual]") {
    const char* dir = std::getenv("ES_GALAXY_DIR");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(dir != nullptr);
    ScriptFolders f;
    f.app = R"(D:\Gry\Gra)";
    for (const auto& e : fs::directory_iterator(dir)) {
        const auto h = inno_header(e.path());
        REQUIRE(h.has_value());
        const auto steps = galaxy_steps(inno_registry(*h), f, "1", "en");
        std::size_t regs = 0;
        for (const ScriptStep& s : steps) {
            regs += s.kind == ScriptStep::Kind::registry ? 1 : 0;
        }
        std::cout << e.path().filename().string() << " " << inno_registry(*h).size() << " " << regs << " "
                  << steps.size() - regs << "\n";
    }
}
