#include "es/common/casefold.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using es::common::check_no_case_duplicates;
using es::common::Errc;
using es::common::fold_name_utf8;
using es::common::fold_path_utf8;

TEST_CASE("fold_path i fold_name: ASCII i podstawowe litery", "[fast][casefold]") {
    for (const auto fold : {fold_path_utf8, fold_name_utf8}) {
        CHECK(fold("README.TXT").value() == "readme.txt");
        CHECK(fold("Gra (USA)/Dane.BIN").value() == "gra (usa)/dane.bin");
        CHECK(fold("ŁÓDŹ").value() == "łódź");
        CHECK(fold("ПРИВЕТ").value() == "привет");
        CHECK(fold("").value().empty());
    }
}

TEST_CASE("fold_path: sharp-s jak NTFS - sS i capital sharp-s sa rowne, ss nie", "[fast][casefold]") {
    CHECK(fold_path_utf8("ẞ").value() == "ß");
    CHECK(fold_path_utf8("ß").value() == "ß");
    CHECK(fold_path_utf8("STRAẞE").value() == fold_path_utf8("straße").value());
    CHECK(fold_path_utf8("STRASSE").value() != fold_path_utf8("Straße").value());
}

TEST_CASE("fold_name: sharp-s i capital sharp-s daja ss (pelny case folding)", "[fast][casefold]") {
    CHECK(fold_name_utf8("ß").value() == "ss");
    CHECK(fold_name_utf8("ẞ").value() == "ss");
    CHECK(fold_name_utf8("STRASSE").value() == fold_name_utf8("Straße").value());
    CHECK(fold_name_utf8("STRASSE").value() == fold_name_utf8("STRAẞE").value());
    CHECK(fold_name_utf8("ﬃ").value() == "ffi");
}

TEST_CASE("fold_path: dotted capital I bez zmian, dotless i jako i", "[fast][casefold]") {
    CHECK(fold_path_utf8("İ").value() == "İ");
    CHECK(fold_path_utf8("I").value() == "i");
    // U+0131: reguła ręczna zgodna z NTFS $UpCase (założenie do weryfikacji), patrz casefold.cpp.
    CHECK(fold_path_utf8("ı").value() == "i");
    const std::vector<std::string> dotless = {"ı.txt", "I.txt"};
    CHECK(check_no_case_duplicates(dotless).error().code == Errc::duplicate_path);
}

TEST_CASE("fold_name: dotted capital I daje i + U+0307", "[fast][casefold]") {
    const std::string dotted_i = "i\xCC\x87";  // i + U+0307
    CHECK(fold_name_utf8("İ").value() == dotted_i);
    CHECK(fold_name_utf8("İ").value() != fold_name_utf8("i").value());
    CHECK(fold_name_utf8("ı").value() == "i");
}

TEST_CASE("fold: sigma koncowa, grecki i Kelvin", "[fast][casefold]") {
    for (const auto fold : {fold_path_utf8, fold_name_utf8}) {
        CHECK(fold("Σ").value() == "σ");
        CHECK(fold("ς").value() == "σ");
        CHECK(fold("ΟΔΟΣ").value() == fold("οδος").value());
        CHECK(fold("\xE2\x84\xAA").value() == "k");  // U+212A KELVIN SIGN
    }
}

TEST_CASE("fold jest idempotentny", "[fast][casefold]") {
    for (const auto fold : {fold_path_utf8, fold_name_utf8}) {
        for (const char* s : {"README", "Straße", "İstanbul", "ΟΔΟΣ", "ǅ", "ﬃ", "Ａｂｃ"}) {
            auto once = fold(s);
            REQUIRE(once.has_value());
            CHECK(fold(*once).value() == *once);
        }
    }
}

TEST_CASE("fold_path zachowuje liczbe punktow kodowych (jeden na jeden)", "[fast][casefold]") {
    for (const std::u32string s : {U"Straße", U"STRAẞE", U"İstanbul", U"ﬃ", U"ǅ", U"ΟΔΟΣ"}) {
        CHECK(es::common::fold_path(s).size() == s.size());
    }
    CHECK(es::common::fold_name(U"ﬃ").size() == 3);  // pełne złożenie rozwija ligaturę
    CHECK(fold_path_utf8("ﬃ").value() == "ﬃ");       // proste jej nie zmienia
}

TEST_CASE("fold odrzuca niepoprawne UTF-8", "[fast][casefold]") {
    for (const auto fold : {fold_path_utf8, fold_name_utf8}) {
        auto r = fold("a\xFF");
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::invalid_utf8);
    }
}

TEST_CASE("check_no_case_duplicates wykrywa duplicate_path (reguly sciezek)", "[fast][casefold]") {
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
    SECTION("ß i ẞ to ten sam plik, ß i ss nie") {
        const std::vector<std::string> paths = {
            "stra\xC3\x9F"
            "e",
            "STRAẞE"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::duplicate_path);
        const std::vector<std::string> paths2 = {"straße", "STRASSE"};
        CHECK(check_no_case_duplicates(paths2).has_value());
    }
    SECTION("İ, rozłożone i + U+0307 oraz i to trzy różne pliki") {
        const std::vector<std::string> paths = {"İ", "i\xCC\x87", "i"};
        CHECK(check_no_case_duplicates(paths).has_value());
    }
    SECTION("niepoprawne UTF-8") {
        const std::vector<std::string> paths = {"a", "b\xC0"};
        CHECK(check_no_case_duplicates(paths).error().code == Errc::invalid_utf8);
    }
}
