#include "es/common/utf8.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::common;

TEST_CASE("UTF-8 round-trip przez UTF-32 i UTF-16", "[fast][utf8]") {
    for (const std::string_view s : {std::string_view("abc"), std::string_view("zażółć gęślą jaźń"),
                                     std::string_view("😀 €"), std::string_view("")}) {
        auto u32 = utf8_to_utf32(s);
        REQUIRE(u32.has_value());
        CHECK(utf32_to_utf8(*u32) == s);
        auto u16 = utf8_to_utf16(s);
        REQUIRE(u16.has_value());
        auto back = utf16_to_utf8(*u16);
        REQUIRE(back.has_value());
        CHECK(*back == s);
    }
}

TEST_CASE("UTF-16 ma pary surogatow dla znakow poza BMP", "[fast][utf8]") {
    auto u16 = utf8_to_utf16("😀");
    REQUIRE(u16.has_value());
    REQUIRE(u16->size() == 2);
    CHECK((*u16)[0] == 0xD83D);
    CHECK((*u16)[1] == 0xDE00);
}

TEST_CASE("is_valid_utf8 odrzuca bledne sekwencje", "[fast][utf8]") {
    CHECK(is_valid_utf8("ok ł €😀"));
    CHECK_FALSE(is_valid_utf8("\xC0\xAF"));
    CHECK_FALSE(is_valid_utf8("\xE0\x80\xAF"));
    CHECK_FALSE(is_valid_utf8("\xED\xA0\x80"));
    CHECK_FALSE(is_valid_utf8("\xF4\x90\x80\x80"));
    CHECK_FALSE(is_valid_utf8("\x80"));
    CHECK_FALSE(is_valid_utf8("\xE2\x82"));
    CHECK_FALSE(is_valid_utf8("\xFF"));
    auto r = utf8_to_utf32("ab\xFF");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::invalid_utf8);
}

TEST_CASE("UTF-16 z niesparowanym surogatem jest odrzucane", "[fast][utf8]") {
    CHECK_FALSE(utf16_to_utf8(std::u16string(1, char16_t{0xD800})).has_value());
    CHECK_FALSE(utf16_to_utf8(std::u16string(1, char16_t{0xDC00})).has_value());
    CHECK_FALSE(utf16_to_utf8(std::u16string{char16_t{0xD800}, u'a'}).has_value());
}

TEST_CASE("utf32_to_utf8 zastepuje wartosci nieskalarne", "[fast][utf8]") {
    CHECK(utf32_to_utf8(std::u32string(1, char32_t{0xD800})) == "\xEF\xBF\xBD");
    CHECK(utf32_to_utf8(std::u32string(1, char32_t{0x110000})) == "\xEF\xBF\xBD");
}
