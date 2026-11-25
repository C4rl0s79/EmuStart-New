#include "es/common/casefold.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using es::common::check_no_case_duplicates;
using es::common::Errc;
using es::common::fold_utf8;

TEST_CASE("fold: ASCII i podstawowe litery", "[fast][casefold]") {
    CHECK(fold_utf8("README.TXT").value() == "readme.txt");
    CHECK(fold_utf8("Gra (USA)/Dane.BIN").value() == "gra (usa)/dane.bin");
    CHECK(fold_utf8("ŁÓDŹ").value() == "łódź");
    CHECK(fold_utf8("ПРИВЕТ").value() == "привет");
    CHECK(fold_utf8("").value().empty());
}

TEST_CASE("fold: sharp-s i capital sharp-s daja ss (pelny case folding)", "[fast][casefold]") {
    CHECK(fold_utf8("ß").value() == "ss");
    CHECK(fold_utf8("ẞ").value() == "ss");
    CHECK(fold_utf8("STRASSE").value() == fold_utf8("Straße").value());
    CHECK(fold_utf8("STRASSE").value() == fold_utf8("STRAẞE").value());
}

TEST_CASE("fold: dotted capital I daje i + U+0307, a dotless i bez zmian", "[fast][casefold]") {
    const std::string dotted_i = "i\xCC\x87";  // i + U+0307
    CHECK(fold_utf8("İ").value() == dotted_i);
    CHECK(fold_utf8("İ").value() != fold_utf8("i").value());
    CHECK(fold_utf8("I").value() == "i");
    // U+0131: reguła ręczna zgodna z NTFS $UpCase (założenie do weryfikacji), patrz casefold.cpp.
    CHECK(fold_utf8("ı").value() == "i");
    const std::vector<std::string> dotless = {"ı.txt", "I.txt"};
    CHECK(check_no_case_duplicates(dotless).error().code == Errc::duplicate_path);
}

TEST_CASE("fold: sigma koncowa i grecki", "[fast][casefold]") {
    CHECK(fold_utf8("Σ").value() == "σ");
    CHECK(fold_utf8("ς").value() == "σ");
    CHECK(fold_utf8("ΟΔΟΣ").value() == fold_utf8("οδος").value());
}

TEST_CASE("fold jest idempotentny", "[fast][casefold]") {
    for (const char* s : {"README", "Straße", "İstanbul", "ΟΔΟΣ", "ǅ", "ﬃ", "Ａｂｃ"}) {
        auto once = fold_utf8(s);
        REQUIRE(once.has_value());
        CHECK(fold_utf8(*once).value() == *once);
    }
}

TEST_CASE("fold odrzuca niepoprawne UTF-8", "[fast][casefold]") {
    auto r = fold_utf8("a\xFF");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::invalid_utf8);
}

TEST_CASE("check_no_case_duplicates wykrywa duplicate_path", "[fast][casefold]") {
    SECTION("różne ścieżki") {
        const std::vector<std::string> paths = {"a/b", "a/c", "A/D"};
        CHECK(check_no_case_duplicates(paths).has_value());
    }
    SECTION("tylko wielkość liter") {
        const std::vector<std::string> paths = {"Dir/File.TXT", "x", "dir/file.txt"};
        auto r = check_no_case_duplicates(paths);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::duplicate_path);
    }
    SECTION("identyczne ścieżki") {
        const std::vector<std::string> paths = {"a", "a"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::duplicate_path);
    }
    SECTION("ß, ẞ i ss") {
        const std::vector<std::string> paths = {
            "stra\xC3\x9F"
            "e",
            "STRAẞE"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::duplicate_path);
        const std::vector<std::string> paths2 = {"straße", "STRASSE"};
        CHECK(check_no_case_duplicates(paths2).error().code == Errc::duplicate_path);
    }
    SECTION("İ i rozłożone i + U+0307") {
        const std::vector<std::string> paths = {"İ", "i\xCC\x87"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::duplicate_path);
        const std::vector<std::string> paths2 = {"İ", "i"};
        CHECK(check_no_case_duplicates(paths2).has_value());
    }
    SECTION("niepoprawne UTF-8") {
        const std::vector<std::string> paths = {"a", "b\xC0"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::invalid_utf8);
    }
}
