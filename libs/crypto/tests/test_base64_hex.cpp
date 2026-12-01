#include "es/common/result.hpp"
#include "es/crypto/base64.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

using namespace es::crypto;

namespace {

std::string b64(std::string_view s) {
    return base64url_encode(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
}

}  // namespace

TEST_CASE("base64url: wektory RFC 4648 bez dopelnienia", "[fast][base64]") {
    CHECK(b64("") == "");
    CHECK(b64("f") == "Zg");
    CHECK(b64("fo") == "Zm8");
    CHECK(b64("foo") == "Zm9v");
    CHECK(b64("foob") == "Zm9vYg");
    CHECK(b64("fooba") == "Zm9vYmE");
    CHECK(b64("foobar") == "Zm9vYmFy");
}

TEST_CASE("base64url: alfabet URL", "[fast][base64]") {
    const std::vector<std::uint8_t> data = {0xFB, 0xFF, 0xFE};
    CHECK(base64url_encode(data) == "-__-");
}

TEST_CASE("hex: round-trip i bledy", "[fast][hex]") {
    const std::vector<std::uint8_t> data = {0x00, 0x01, 0xAB, 0xFF};
    CHECK(to_hex(data) == "0001abff");
    CHECK(from_hex("0001abff").value() == data);
    CHECK(from_hex("0001ABFF").value() == data);
    CHECK(from_hex("").value().empty());
    CHECK(from_hex("abc").error().code == es::common::Errc::invalid_argument);
    CHECK(from_hex("zz").error().code == es::common::Errc::invalid_argument);
    CHECK(from_hex("0x").error().code == es::common::Errc::invalid_argument);
}

TEST_CASE("sha256_from_hex: tylko 64 male znaki hex", "[fast][crypto]") {
    const std::string ok(64, 'a');
    const auto d = es::crypto::sha256_from_hex(ok);
    REQUIRE(d.has_value());
    CHECK((*d)[0] == 0xaa);
    CHECK(es::crypto::to_hex(*d) == ok);
    CHECK_FALSE(es::crypto::sha256_from_hex(std::string(64, 'A')).has_value());
    CHECK_FALSE(es::crypto::sha256_from_hex(std::string(63, 'a')).has_value());
    CHECK_FALSE(es::crypto::sha256_from_hex(std::string(64, 'g')).has_value());
    CHECK_FALSE(es::crypto::sha256_from_hex("").has_value());
}
