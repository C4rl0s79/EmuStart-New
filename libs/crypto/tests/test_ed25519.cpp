// Wektory RFC 8032 §7.1 (TEST 1, 2, 3 i SHA(abc)); weryfikacja kluczem publicznym.

#include "es/crypto/ed25519.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace es::crypto;

namespace {

struct Vector {
    const char* name;
    const char* public_key;
    const char* message;
    const char* signature;
};

const Vector kVectors[] = {
    {"TEST 1", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f"
     "0595bb"
     "e24655141438e7a100b"},
    {"TEST 2", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2ea"
     "eb4302"
     "aeeb00d291612bb0c00"},
    {"TEST 3", "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e"
     "9716ed"
     "28dc027beceea1ec40a"},
    {"TEST SHA(abc)", "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d442"
     "3643c"
     "e80e2a9ac94fa54ca49f",
     "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b58909351fc9ac90b3ecfdfbc7c66431e0303dca179"
     "c138ac"
     "17ad9bef1177331a704"},
};

std::vector<std::uint8_t> bytes(const char* hex) {
    return from_hex(hex).value();
}

}  // namespace

TEST_CASE("Ed25519: wektory RFC 8032 weryfikuja sie", "[fast][ed25519]") {
    for (const Vector& v : kVectors) {
        INFO(v.name);
        CHECK(ed25519_verify(bytes(v.public_key), bytes(v.message), bytes(v.signature)));
    }
}

TEST_CASE("Ed25519: zmieniona wiadomosc, podpis albo klucz nie przechodzi", "[fast][ed25519]") {
    const Vector& v = kVectors[1];
    const auto pub = bytes(v.public_key);
    const auto msg = bytes(v.message);
    const auto sig = bytes(v.signature);
    REQUIRE(ed25519_verify(pub, msg, sig));

    SECTION("wiadomość") {
        auto bad = msg;
        bad[0] ^= 0x01;
        CHECK_FALSE(ed25519_verify(pub, bad, sig));
        CHECK_FALSE(ed25519_verify(pub, std::vector<std::uint8_t>{}, sig));
        auto longer = msg;
        longer.push_back(0);
        CHECK_FALSE(ed25519_verify(pub, longer, sig));
    }
    SECTION("podpis, każdy bajt") {
        for (std::size_t i = 0; i < sig.size(); ++i) {
            auto bad = sig;
            bad[i] ^= 0x01;
            INFO("bajt " << i);
            CHECK_FALSE(ed25519_verify(pub, msg, bad));
        }
    }
    SECTION("klucz") {
        auto bad = pub;
        bad[31] ^= 0x01;
        CHECK_FALSE(ed25519_verify(bad, msg, sig));
        CHECK_FALSE(ed25519_verify(bytes(kVectors[0].public_key), msg, sig));
    }
}

TEST_CASE("Ed25519: zla dlugosc klucza lub podpisu", "[fast][ed25519]") {
    const Vector& v = kVectors[0];
    const auto pub = bytes(v.public_key);
    const auto sig = bytes(v.signature);
    const std::vector<std::uint8_t> msg;
    CHECK_FALSE(ed25519_verify(std::vector<std::uint8_t>(pub.begin(), pub.end() - 1), msg, sig));
    CHECK_FALSE(ed25519_verify(pub, msg, std::vector<std::uint8_t>(sig.begin(), sig.end() - 1)));
    auto longer = sig;
    longer.push_back(0);
    CHECK_FALSE(ed25519_verify(pub, msg, longer));
    CHECK_FALSE(ed25519_verify({}, msg, {}));
}

TEST_CASE("Ed25519: podpis niekanoniczny (S + L) jest odrzucany", "[fast][ed25519]") {
    // RFC 8032 §5.1.7: S musi być < L. Dodajemy L = 2^252 + 27742317777372353535851937790883648493 do S.
    const Vector& v = kVectors[0];
    const auto pub = bytes(v.public_key);
    auto sig = bytes(v.signature);
    const auto order =
        bytes("edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010");  // L, little-endian
    unsigned carry = 0;
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned sum = sig[32 + i] + order[i] + carry;
        sig[32 + i] = static_cast<std::uint8_t>(sum & 0xFFu);
        carry = sum >> 8;
    }
    CHECK_FALSE(ed25519_verify(pub, {}, sig));
}

TEST_CASE("Ed25519: S == L i S = L - 1 + 2^k sa odrzucane jawnie", "[fast][ed25519]") {
    const Vector& v = kVectors[0];
    const auto pub = bytes(v.public_key);
    auto sig = bytes(v.signature);
    const auto order = bytes("edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010");
    // S == L
    std::copy(order.begin(), order.end(), sig.begin() + 32);
    CHECK_FALSE(ed25519_verify(pub, {}, sig));
    // S o jeden bit wyzszy niz dozwolony (bajt 63 = 0xFF)
    sig[63] = 0xFF;
    CHECK_FALSE(ed25519_verify(pub, {}, sig));
}
