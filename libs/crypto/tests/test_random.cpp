#include "es/common/result.hpp"
#include "es/crypto/random.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string>

using namespace es::crypto;

TEST_CASE("random_token: dlugosc, alfabet i unikalnosc", "[fast][random]") {
    std::set<std::string> seen;
    for (int i = 0; i < 200; ++i) {
        auto t = random_token();
        REQUIRE(t.has_value());
        CHECK(t->size() == 43);
        CHECK(std::all_of(t->begin(), t->end(), [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                   c == '_';
        }));
        seen.insert(*t);
    }
    CHECK(seen.size() == 200);
}

TEST_CASE("random_token: dlugosci posrednie i minimum", "[fast][random]") {
    CHECK(random_token(16).value().size() == 22);
    CHECK(random_token(33).value().size() == 44);
    auto small = random_token(15);
    REQUIRE_FALSE(small.has_value());
    CHECK(small.error().code == es::common::Errc::invalid_argument);
}

TEST_CASE("random_bytes: rozmiar i brak samych zer", "[fast][random]") {
    CHECK(random_bytes(0).value().empty());
    auto b = random_bytes(64);
    REQUIRE(b.has_value());
    CHECK(b->size() == 64);
    CHECK(std::any_of(b->begin(), b->end(), [](std::uint8_t x) { return x != 0; }));
    auto c = random_bytes(64);
    CHECK(*b != *c);
}

TEST_CASE("random_token: gorny limit 1024 bajtow", "[fast][random]") {
    auto ok = random_token(kMaxTokenBytes);
    REQUIRE(ok.has_value());
    CHECK(ok->size() == 1366);  // ceil(1024 * 4 / 3) bez dopelnienia
    auto too_big = random_token(kMaxTokenBytes + 1);
    REQUIRE_FALSE(too_big.has_value());
    CHECK(too_big.error().code == es::common::Errc::invalid_argument);
    CHECK_FALSE(random_token(std::size_t{1} << 40).has_value());
}
