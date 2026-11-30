// Przypadki brzegowe safe_rel / safe_join (THREAT-MODEL R2-01): mieszane separatory, niepoprawne UTF-8,
// granice długości, nazwy zarezerwowane z rozszerzeniami i spacjami, własności (idempotencja, brak ucieczki
// z korzenia po normalizacji) na wejściach generowanych deterministycznie.

#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

using es::common::Errc;
using es::common::safe_join;
using es::common::safe_rel;

namespace {

void require_rejected(std::string_view bad) {
    std::string shown;
    for (const char c : bad) {
        shown += (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F) ? '?' : c;
    }
    INFO("sciezka: " << shown.substr(0, 80) << " (" << bad.size() << " B)");
    auto r = safe_rel(bad);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::invalid_path);
}

std::string repeat(std::string_view unit, std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
        out += unit;
    }
    return out;
}

}  // namespace

TEST_CASE("safe_rel: mieszane separatory daja kanoniczne slashe", "[fast][path][edge]") {
    CHECK(safe_rel("a/b\\c").value() == "a/b/c");
    CHECK(safe_rel("a\\b/c\\d.txt").value() == "a/b/c/d.txt");
    CHECK(safe_rel("a\\b\\c").value() == "a/b/c");
    for (const std::string_view bad : {"a/b\\..\\c", "a\\../b", "a/b\\\\c", "a\\/b", "a/\\b", "a/b\\",
                                       "\\a/b", "a\\.\\b", "a/b\\..", "..\\a/b", "a/b/\\"}) {
        require_rejected(bad);
    }
}

TEST_CASE("safe_rel: wynik jest idempotentny i bez separatorow odwrotnych", "[fast][path][edge]") {
    for (const std::string_view in : {"a\\b/c", "x/y.z", "zażółć\\gęślą", "a/😀\\b"}) {
        auto once = safe_rel(in);
        REQUIRE(once.has_value());
        CHECK(once->find('\\') == std::string::npos);
        auto twice = safe_rel(*once);
        REQUIRE(twice.has_value());
        CHECK(*twice == *once);
    }
}

TEST_CASE("safe_rel: niepoprawne UTF-8 - kolejne klasy bledow", "[fast][path][edge]") {
    require_rejected("\xC0\x80");                    // zapis nadmiarowy NUL
    require_rejected("\xC1\xBF");                    // zapis nadmiarowy U+007F
    require_rejected("a/\xE0\x80\xAF");              // 3-bajtowy zapis nadmiarowy '/'
    require_rejected("a/\xF0\x80\x80\xAF");          // 4-bajtowy zapis nadmiarowy '/'
    require_rejected("a/\xED\xBF\xBF");              // dolny surogat U+DFFF
    require_rejected("a/\xED\xA0\xBD\xED\xB8\x80");  // para surogatów zakodowana osobno (CESU-8)
    require_rejected("a/\xF8\x88\x80\x80\x80");      // 5-bajtowa sekwencja
    require_rejected("a/\xFC\x84\x80\x80\x80\x80");  // 6-bajtowa sekwencja
    require_rejected("a/\x80");                      // samotny bajt kontynuacji
    require_rejected("a/\xBF\xBF");
    require_rejected("a/\xE2\x82");      // obcięty 3-bajtowy
    require_rejected("a/\xF0\x9F\x98");  // obcięty 4-bajtowy
    require_rejected("a/\xE2\x28\xA1");  // zły bajt kontynuacji
    require_rejected("a/\xFE");
    require_rejected("\xFF\xFE");
    // Poprawne granice zakresów.
    CHECK(safe_rel("a/\xED\x9F\xBF").has_value());      // U+D7FF
    CHECK(safe_rel("a/\xEE\x80\x80").has_value());      // U+E000
    CHECK(safe_rel("a/\xF4\x8F\xBF\xBF").has_value());  // U+10FFFF
    CHECK(safe_rel("a/\xC2\x80").has_value());          // U+0080
}

TEST_CASE("safe_rel: nazwy zarezerwowane z rozszerzeniami i spacjami", "[fast][path][edge]") {
    for (const std::string_view bad :
         {"NUL.txt",        "nul  .txt",       "CON  .txt",   "a/COM1 .tar.gz", "a/com1 .x.y",
          "CoN.TxT",        "conin$.txt",      "ConOut$.log", "CLOCK$.x",       "prn.",
          "aux.a.b.c",      "LPT5.txt",        "com0.bin",    "dir/PRN/plik",   "AUX/x",
          "COM\xC2\xB3 .x", "lpt\xC2\xB9.txt", "COM\xC2\xB2", "a\\NUL\\b",      "x/CON.d/y"}) {
        require_rejected(bad);
    }
    // Nazwy tylko podobne do zarezerwowanych pozostają dozwolone.
    for (const std::string_view ok :
         {"CON-1", "CONSOLE", "NUL_", "COM1x", "xCON", "a.con", "COMa", "LPT10", "com10.txt", "PRNT",
          "AUXILIARY.txt", "CLOCK", "CONIN", "my.con.txt", "COM\xC2\xB9x", "COM\xC2\xB4"}) {
        INFO(std::string(ok));
        CHECK(safe_rel(ok).has_value());
    }
}

TEST_CASE("safe_rel: dlugosc segmentu liczona w jednostkach UTF-16 w kazdym segmencie",
          "[fast][path][edge]") {
    // 127 znaków poza BMP + 1 znak ASCII = 255 jednostek; +2 znaki = 256.
    const std::string emoji127 = repeat("😀", 127);
    CHECK(safe_rel(emoji127 + "x").has_value());
    require_rejected(emoji127 + "xx");
    require_rejected("a/" + emoji127 + "xx");
    CHECK(safe_rel("a/" + emoji127 + "x/b").has_value());
    // Zbyt długi segment w środku i na końcu głębokiej ścieżki.
    require_rejected("a/" + std::string(256, 'q') + "/b");
    require_rejected("a/b/c/" + std::string(256, 'q'));
    require_rejected(std::string(256, 'q') + "/a");
    // Ten sam limit po normalizacji separatorów.
    require_rejected("a\\" + std::string(256, 'q'));
    CHECK(safe_rel("a\\" + std::string(255, 'q')).has_value());
    // 2-bajtowe znaki: 255 jednostek = 510 bajtów mieści się, 256 jednostek nie.
    CHECK(safe_rel(repeat("ł", 255)).has_value());
    require_rejected(repeat("ł", 256));
}

TEST_CASE("safe_rel: dlugosc calej sciezki liczona w bajtach UTF-8", "[fast][path][edge]") {
    // Trzy segmenty po 100 znaków euro (300 B) + 3 separatory = 903 B, dopełnione 'a' do 1024 B.
    const std::string seg = repeat("€", 100);
    std::string p = seg + "/" + seg + "/" + seg + "/";
    REQUIRE(p.size() == 903);
    p += std::string(121, 'a');
    CHECK(p.size() == 1024);
    CHECK(safe_rel(p).has_value());
    p += "a";
    CHECK(p.size() == 1025);
    require_rejected(p);
    // To samo z odwrotnymi ukośnikami.
    std::string q;
    for (int i = 0; i < 4; ++i) {
        q += std::string(254, 'x') + "\\";
    }
    q += "abcd";
    CHECK(q.size() == 1024);
    CHECK(safe_rel(q).has_value());
    q += "e";
    require_rejected(q);
    // Bardzo długie wejście jest odrzucane bez problemów.
    require_rejected(std::string(1'000'000, 'x'));
    require_rejected(repeat("a/", 600));
}

TEST_CASE("safe_rel: kazdy bajt sterujacy i U+007F w dowolnym miejscu", "[fast][path][edge]") {
    for (int c = 0; c <= 0x1F; ++c) {
        const std::string ch(1, static_cast<char>(c));
        require_rejected("a" + ch + "b");
        require_rejected(ch + "ab");
        require_rejected("ab" + ch);
        require_rejected("d/" + ch + "/f");
    }
    require_rejected(
        "a\x7F"
        "b");
    require_rejected("\x7F");
    // Znaki sterujące C1 (U+0080-U+009F) nie są na liście R2-01 i nie są odrzucane.
    CHECK(safe_rel("a\xC2\x85"
                   "b")
              .has_value());
}

TEST_CASE("safe_rel: wejscia generowane - wynik zawsze kanoniczny", "[fast][path][edge]") {
    // Deterministyczny generator (LCG). Dla każdego przyjętego wejścia wynik nie zawiera `\`, `//`,
    // segmentów `.`/`..`, wiodącego/końcowego `/`, a ponowna walidacja daje ten sam wynik.
    constexpr std::string_view alphabet = "ab.. /\\:C*";
    std::uint32_t state = 12345;
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        state = state * 1664525u + 1013904223u;
        const unsigned len = 1 + (state >> 24) % 9;
        for (unsigned k = 0; k < len; ++k) {
            state = state * 1664525u + 1013904223u;
            s += alphabet[(state >> 16) % alphabet.size()];
        }
        auto r = safe_rel(s);
        if (!r) {
            CHECK(r.error().code == Errc::invalid_path);
            continue;
        }
        ++accepted;
        const std::string& out = *r;
        INFO("wejscie: " << s << " wynik: " << out);
        REQUIRE_FALSE(out.empty());
        CHECK(out.find('\\') == std::string::npos);
        CHECK(out.find("//") == std::string::npos);
        CHECK(out.front() != '/');
        CHECK(out.back() != '/');
        CHECK(out.back() != '.');
        CHECK(out.back() != ' ');
        CHECK(out.find(':') == std::string::npos);
        CHECK(out != ".");
        CHECK(out != "..");
        CHECK(out.rfind("../", 0) != 0);
        CHECK(out.rfind("./", 0) != 0);
        CHECK(out.find("/../") == std::string::npos);
        CHECK(out.find("/./") == std::string::npos);
        CHECK_FALSE(out.ends_with("/.."));
        CHECK_FALSE(out.ends_with("/."));
        CHECK(safe_rel(out).value() == out);
    }
    CHECK(accepted > 100);  // generator trafia także w poprawne ścieżki
}

TEST_CASE("safe_join: wynik po normalizacji leksykalnej nie wychodzi z korzenia", "[fast][path][edge]") {
    const std::filesystem::path root = std::filesystem::path("base") / "dir";
    const std::filesystem::path normalized_root = root.lexically_normal();
    for (const std::string_view rel :
         {"a", "a/b", "a\\b/c", "..a", ".a/..b", "%2e%2e/x", "a b/c d", "zażółć/gęślą", "x/😀"}) {
        INFO(std::string(rel));
        auto r = safe_join(root, rel);
        REQUIRE(r.has_value());
        CHECK(*r == r->lexically_normal());
        const auto relative = r->lexically_relative(normalized_root);
        REQUIRE_FALSE(relative.empty());
        for (const auto& part : relative) {
            CHECK(part != "..");
            CHECK(part != ".");
        }
        // generic_string() rzuca na Windows dla znaków spoza strony kodowej, więc porównujemy tylko ASCII.
        if (std::all_of(rel.begin(), rel.end(),
                        [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
            CHECK(r->generic_string().starts_with(normalized_root.generic_string() + "/"));
        }
        CHECK(*r->begin() == *normalized_root.begin());
    }
    // Próby ucieczki w różnych kształtach.
    for (const std::string_view bad :
         {"a/../../x", "a/b/../../../x", "..\\x", "a\\..\\..\\x", "a/b/c/../../../..", "../base/dir/x",
          "./../x", "a/..", "/", "\\", "//", "C:/x", "c:\\x", "\\\\?\\C:\\x", "\\\\.\\PhysicalDrive0",
          "a/b/../..", "a../b"}) {
        INFO(std::string(bad));
        auto r = safe_join(root, bad);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::invalid_path);
    }
}

TEST_CASE("safe_join: korzen absolutny, z koncowym separatorem i z kropkami w korzeniu",
          "[fast][path][edge]") {
    const std::filesystem::path abs = std::filesystem::temp_directory_path() / "es-safe-join-test";
    auto a = safe_join(abs, "x/y.bin");
    REQUIRE(a.has_value());
    CHECK(a->lexically_relative(abs).generic_string() == "x/y.bin");

    auto trailing = safe_join(std::filesystem::path("root/"), "f");
    REQUIRE(trailing.has_value());
    CHECK(trailing->generic_string() == "root/f");

    // `..` należące do korzenia (decyzja wywołującego) nie jest dotykane, a rel nadal nie ucieknie.
    auto dots = safe_join(std::filesystem::path("../outside"), "f");
    REQUIRE(dots.has_value());
    CHECK(dots->generic_string() == "../outside/f");
    CHECK_FALSE(safe_join(std::filesystem::path("../outside"), "../f").has_value());
}

TEST_CASE("safe_join: wejscia generowane nigdy nie uciekaja z korzenia", "[fast][path][edge]") {
    const std::filesystem::path root = std::filesystem::path("R") / "game";
    constexpr std::string_view alphabet = "a.b/\\ :~";
    std::uint32_t state = 987654321;
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        state = state * 1664525u + 1013904223u;
        const unsigned len = 1 + (state >> 24) % 10;
        for (unsigned k = 0; k < len; ++k) {
            state = state * 1664525u + 1013904223u;
            s += alphabet[(state >> 16) % alphabet.size()];
        }
        auto r = safe_join(root, s);
        // safe_join przyjmuje dokładnie to, co safe_rel.
        CHECK(r.has_value() == safe_rel(s).has_value());
        if (!r) {
            continue;
        }
        ++accepted;
        INFO("wejscie: " << s << " wynik: " << r->generic_string());
        CHECK(*r == r->lexically_normal());
        CHECK(r->generic_string().starts_with("R/game/"));
        for (const auto& part : r->lexically_relative(root)) {
            CHECK(part != "..");
        }
    }
    CHECK(accepted > 100);
}
