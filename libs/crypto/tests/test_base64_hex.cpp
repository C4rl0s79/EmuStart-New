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
