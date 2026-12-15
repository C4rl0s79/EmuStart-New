// Testy safe_rel / safe_join (THREAT-MODEL R2-01). Przypadki przeniesione z testów starych projektów:
//   - GogGui tests/test_archive.py: PathSafety.test_safe_rel, test_safe_join_stays_inside,
//     test_path_traversal_in_manifest_is_refused, test_fileset_refuses_whole_batch_on_unsafe_path;
//   - EmustartNXT tests/test_security.py:67-72 (test_windows_path_aliases_rejected,
//   test_normal_paths_still_fine).
// Zmiana względem GogGui: ścieżki `/etc/passwd` i `\a\b.txt` (bezwzględne) oraz `a/./b` są teraz odrzucane
// (R2-01), a nie przycinane do postaci względnej.

#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

#include <filesystem>
#include <string>
#include <string_view>

using es::common::Errc;
using es::common::safe_join;
using es::common::safe_rel;

namespace {

void require_rejected(std::string_view bad) {
    INFO("ścieżka: " << std::string(bad));
    auto r = safe_rel(bad);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::invalid_path);
    CHECK_FALSE(r.error().message.empty());
}

}  // namespace

TEST_CASE("safe_rel przyjmuje zwykle sciezki i normalizuje separatory", "[fast][path]") {
    CHECK(safe_rel("a/b.txt").value() == "a/b.txt");
    CHECK(safe_rel("a\\b.txt").value() == "a/b.txt");
    CHECK(safe_rel("bin/game.exe").value() == "bin/game.exe");
    CHECK(safe_rel("plik").value() == "plik");
    // NXT test_normal_paths_still_fine
    CHECK(safe_rel("Jezus/save/Gra (USA).srm").value() == "Jezus/save/Gra (USA).srm");
    CHECK(safe_rel("a~b/c").value() == "a~b/c");
    CHECK(safe_rel("Jezus/_backup/20261013/x").value() == "Jezus/_backup/20261013/x");
    CHECK(safe_rel("Konsola/console.txt").value() == "Konsola/console.txt");
    // Unicode, w tym znaki poza BMP.
    CHECK(safe_rel("zażółć/gęślą jaźń.txt").value() == "zażółć/gęślą jaźń.txt");
    CHECK(safe_rel("a/😀.txt").value() == "a/😀.txt");
    // Nazwy tylko przypominające zarezerwowane.
    CHECK(safe_rel("console.txt").has_value());
    CHECK(safe_rel("com10").has_value());
    CHECK(safe_rel("comma/lpt").has_value());
    CHECK(safe_rel("aux1.txt").has_value());
    CHECK(safe_rel("conx").has_value());
    CHECK(safe_rel(".gitignore").has_value());
    CHECK(safe_rel(" wiodąca spacja/ok").has_value());
}

TEST_CASE("safe_rel odrzuca przechodzenie w gore i sciezki bezwzgledne", "[fast][path]") {
    for (const std::string_view bad : {"..",
                                       ".",
                                       "../x",
                                       "a/../../x",
                                       "a/..",
                                       "a/./b",
                                       "./a",
                                       "a\\..\\b",
                                       "..\\..\\evil.txt",
                                       "a/b/../../..",
                                       "/abs",
                                       "/etc/passwd",
                                       "\\a\\b.txt",
                                       "a//b",
                                       "a/",
                                       "a\\",
                                       "//srv/share",
                                       "\\\\srv\\s",
                                       "\\\\?\\C:\\x",
                                       "//?/C:/x",
                                       "C:x",
                                       "C:\\Windows\\x",
                                       "c:/x",
                                       "a/b/",
                                       ""}) {
        require_rejected(bad);
    }
}

TEST_CASE("safe_rel odrzuca znaki zabronione w nazwach Windows", "[fast][path]") {
    for (const std::string_view bad : {"file.txt:stream", "a:b", "a/b:c/d", "a<b", "a>b", "a\"b", "a|b",
                                       "a?b", "a*b", "a/*.txt", "x::$DATA"}) {
        require_rejected(bad);
    }
}

TEST_CASE("safe_rel odrzuca znaki sterujace", "[fast][path]") {
    require_rejected(std::string("a\0b", 3));
    require_rejected(std::string("\0", 1));
    require_rejected("Jez\x01us");
    require_rejected("a\x1f");
    require_rejected("a\tb");
    require_rejected("a\nb");
    require_rejected("a\rb");
    require_rejected("a\x7f");
    CHECK(safe_rel("a\x20"
                   "b")
              .has_value());  // U+0020 jest dozwolone w środku
}

TEST_CASE("safe_rel odrzuca koncowa kropke i spacje", "[fast][path]") {
    // NXT test_windows_path_aliases_rejected
    for (const std::string_view bad :
         {"Jezus.", "Jezus ", "Jezus./save/x.srm", "Jezus /save", "a/b.", "a/b ", "a/...", "COM1."}) {
        require_rejected(bad);
    }
}

TEST_CASE("safe_rel odrzuca zarezerwowane nazwy urzadzen Windows", "[fast][path]") {
    for (const std::string_view bad : {"CON",
                                       "con",
                                       "Con",
                                       "con.txt",
                                       "CON.tar.gz",
                                       "a/CON",
                                       "a/nul.txt",
                                       "Jezus/NUL",
                                       "PRN",
                                       "aux",
                                       "NUL",
                                       "COM1",
                                       "com9",
                                       "COM0",
                                       "LPT1",
                                       "lpt9.log",
                                       "LPT0",
                                       "CONIN$",
                                       "CONOUT$",
                                       "CLOCK$",
                                       "con .txt",
                                       "COM\xC2\xB9",
                                       "com\xC2\xB2.txt",
                                       "LPT\xC2\xB3",
                                       "x/COM\xC2\xB9/y"}) {
        require_rejected(bad);
    }
}

TEST_CASE("safe_rel odrzuca niepoprawne UTF-8", "[fast][path]") {
    require_rejected("a/\xC0\xAF");          // zapis nadmiarowy (overlong) znaku '/'
    require_rejected("a/\xED\xA0\x80");      // surogat U+D800
    require_rejected("a/\xF4\x90\x80\x80");  // powyżej U+10FFFF
    require_rejected("a/\xFF");
    require_rejected("a/\xC3");  // obcięta sekwencja
}

TEST_CASE("safe_rel egzekwuje limity dlugosci", "[fast][path]") {
    SECTION("segment 255 jednostek UTF-16 przechodzi, 256 nie") {
        CHECK(safe_rel(std::string(255, 'x')).has_value());
        require_rejected(std::string(256, 'x'));
        // 127 znaków poza BMP = 254 jednostki, 128 = 256 jednostek.
        std::string emoji127;
        for (int i = 0; i < 127; ++i) {
            emoji127 += "😀";
        }
        CHECK(safe_rel(emoji127).has_value());
        require_rejected(emoji127 + "😀");
        // 255 jednostek BMP w trzech bajtach (765 B) mieści się w limicie ścieżki.
        std::string euro255;
        for (int i = 0; i < 255; ++i) {
            euro255 += "€";
        }
        CHECK(safe_rel(euro255).has_value());
    }
    SECTION("ścieżka 1024 bajty przechodzi, 1025 nie") {
        std::string p;
        for (int i = 0; i < 4; ++i) {
            p += std::string(254, 'x') + "/";
        }
        p += "abcd";
        REQUIRE(p.size() == 1024);
        CHECK(safe_rel(p).has_value());
        p += "e";
        REQUIRE(p.size() == 1025);
        require_rejected(p);
    }
}

TEST_CASE("safe_join zostaje wewnatrz katalogu bazowego", "[fast][path]") {
    const std::filesystem::path root = std::filesystem::path("root") / "game";

    auto ok = safe_join(root, "x/y.txt");
    REQUIRE(ok.has_value());
    CHECK(ok->lexically_relative(root).generic_string() == "x/y.txt");
    CHECK(ok->generic_string().starts_with("root/game/"));

    auto backslashes = safe_join(root, "bin\\game.exe");
    REQUIRE(backslashes.has_value());
    CHECK(backslashes->lexically_relative(root).generic_string() == "bin/game.exe");

    // GogGui: ..\..\evil.txt nie może wyjść z katalogu gry.
    for (const std::string_view bad :
         {"..\\..\\evil.txt", "../evil.txt", "a/../../evil.txt", "/evil.txt", "C:\\evil.txt"}) {
        INFO(std::string(bad));
        auto r = safe_join(root, bad);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::invalid_path);
    }
}

TEST_CASE("safe_join odrzuca pusty katalog bazowy", "[fast][path]") {
    auto r = safe_join(std::filesystem::path{}, "a");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::invalid_argument);
}

TEST_CASE("safe_join: cala partia z jedna zla sciezka jest odrzucana sciezka po sciezce", "[fast][path]") {
    // GogGui test_fileset_refuses_whole_batch_on_unsafe_path: wywołujący waliduje każdą ścieżkę przed
    // zapisem.
    const std::filesystem::path root = "game";
    int ok = 0;
    int refused = 0;
    for (const std::string_view p : {"ok.txt", "..\\out.txt"}) {
        (safe_join(root, p).has_value() ? ok : refused) += 1;
    }
    CHECK(ok == 1);
    CHECK(refused == 1);
}

// 5c-26: jedyna konwersja ścieżka ↔ UTF-8 i strona kodowa procesu z manifestu (`cmake/utf8.manifest`).
TEST_CASE("Sciezka i UTF-8: utf8_of/path_of w obie strony, manifest UTF-8 w procesie", "[fast][common]") {
    const std::string name = "Ścieżka dźwiękowa — サウンド.zip";
    const std::filesystem::path p = es::common::path_of(name);
    CHECK(p.wstring() == L"Ścieżka dźwiękowa — サウンド.zip");
    CHECK(es::common::utf8_of(p) == name);
#ifdef _WIN32
    CHECK(GetACP() == CP_UTF8);               // manifest dołączony do programu
    CHECK(std::filesystem::path(name) == p);  // niejawna konwersja też jako UTF-8
    CHECK(es::common::utf8_of(p) == p.string());
#endif
}
