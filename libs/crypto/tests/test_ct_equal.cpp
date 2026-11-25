// Porównanie w stałym czasie (R2-03). Test funkcjonalny: samego braku wczesnego wyjścia nie da się
// wiarygodnie zmierzyć w teście jednostkowym, więc gwarancję daje to, że `ct_equal` jest jedyną funkcją
// porównującą sekrety i opiera się na CRYPTO_memcmp (kod w libs/crypto/src/ct.cpp). Tu sprawdzamy poprawność
// dla każdej pozycji różnicy.

#include "es/crypto/ct.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

using es::crypto::ct_equal;

TEST_CASE("ct_equal: rowne i rozne dane", "[fast][ct]") {
    CHECK(ct_equal(std::string_view("token"), std::string_view("token")));
    CHECK_FALSE(ct_equal(std::string_view("token"), std::string_view("tokeN")));
    CHECK(ct_equal(std::string_view(""), std::string_view("")));
    CHECK(ct_equal(std::span<const std::uint8_t>{}, std::span<const std::uint8_t>{}));
}

TEST_CASE("ct_equal: roznica na kazdej pozycji jest wykrywana", "[fast][ct]") {
    const std::vector<std::uint8_t> base(64, 0xAB);
    for (std::size_t i = 0; i < base.size(); ++i) {
        for (const int bit : {0x01, 0x80}) {
            std::vector<std::uint8_t> other = base;
            other[i] = static_cast<std::uint8_t>(other[i] ^ bit);
            CHECK_FALSE(ct_equal(base, other));
        }
    }
    CHECK(ct_equal(base, std::vector<std::uint8_t>(base)));
}

TEST_CASE("ct_equal: rozne dlugosci to false", "[fast][ct]") {
    CHECK_FALSE(ct_equal(std::string_view("abc"), std::string_view("abcd")));
    CHECK_FALSE(ct_equal(std::string_view(""), std::string_view("a")));
    const std::vector<std::uint8_t> a{1, 2, 3};
    const std::vector<std::uint8_t> b{1, 2};
    CHECK_FALSE(ct_equal(a, b));
}

TEST_CASE("ct_equal: bajty zerowe w srodku nie skracaja porownania", "[fast][ct]") {
    CHECK_FALSE(ct_equal(std::string_view("a\0b", 3), std::string_view("a\0c", 3)));
    CHECK(ct_equal(std::string_view("a\0b", 3), std::string_view("a\0b", 3)));
}
