// Ed25519: odrzucanie klucza i podpisu złej długości dla każdej długości w zakresie oraz zdegenerowane dane
// o poprawnej długości (wektory RFC 8032 są w test_ed25519.cpp).

#include "es/crypto/ed25519.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <span>
#include <vector>

using namespace es::crypto;

namespace {

// RFC 8032 §7.1, TEST 2.
std::vector<std::uint8_t> pub() {
    return from_hex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c").value();
}
std::vector<std::uint8_t> msg() {
    return from_hex("72").value();
}
std::vector<std::uint8_t> sig() {
    return from_hex(
               "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11"
               "d8c"
               "387b2eaeb4302aeeb00d291612bb0c00")
        .value();
}

}  // namespace

TEST_CASE("Ed25519: stale rozmiary", "[fast][ed25519][edge]") {
    STATIC_REQUIRE(kEd25519PublicKeySize == 32);
    STATIC_REQUIRE(kEd25519SignatureSize == 64);
    REQUIRE(pub().size() == kEd25519PublicKeySize);
    REQUIRE(sig().size() == kEd25519SignatureSize);
    REQUIRE(ed25519_verify(pub(), msg(), sig()));
}

TEST_CASE("Ed25519: klucz o dlugosci innej niz 32 jest odrzucany (0..80)", "[fast][ed25519][edge]") {
    const auto good = pub();
    for (std::size_t n = 0; n <= 80; ++n) {
        if (n == kEd25519PublicKeySize) {
            continue;
        }
        std::vector<std::uint8_t> key(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            key[i] = good[i % good.size()];  // prefiks/powtórzenie poprawnego klucza
        }
        INFO("dlugosc klucza: " << n);
        CHECK_FALSE(ed25519_verify(key, msg(), sig()));
    }
}

TEST_CASE("Ed25519: podpis o dlugosci innej niz 64 jest odrzucany (0..130)", "[fast][ed25519][edge]") {
    const auto good = sig();
    for (std::size_t n = 0; n <= 130; ++n) {
        if (n == kEd25519SignatureSize) {
            continue;
        }
        std::vector<std::uint8_t> bad(n, 0);
        for (std::size_t i = 0; i < n && i < good.size(); ++i) {
            bad[i] = good[i];  // poprawny prefiks, reszta zerami
        }
        INFO("dlugosc podpisu: " << n);
        CHECK_FALSE(ed25519_verify(pub(), msg(), bad));
    }
}

TEST_CASE("Ed25519: podpis z doklejonym lub obcietym bajtem nie przechodzi", "[fast][ed25519][edge]") {
    auto longer = sig();
    longer.push_back(0x00);
    CHECK_FALSE(ed25519_verify(pub(), msg(), longer));
    auto shorter = sig();
    shorter.pop_back();
    CHECK_FALSE(ed25519_verify(pub(), msg(), shorter));
    auto key_longer = pub();
    key_longer.push_back(0x00);
    CHECK_FALSE(ed25519_verify(key_longer, msg(), sig()));
}

TEST_CASE("Ed25519: zdegenerowane dane o poprawnej dlugosci nie przechodza", "[fast][ed25519][edge]") {
    const std::vector<std::uint8_t> zero_sig(64, 0x00);
    const std::vector<std::uint8_t> ff_sig(64, 0xFF);
    const std::vector<std::uint8_t> ff_key(32, 0xFF);  // y >= p: kodowanie niekanoniczne
    CHECK_FALSE(ed25519_verify(pub(), msg(), zero_sig));
    CHECK_FALSE(ed25519_verify(pub(), msg(), ff_sig));
    CHECK_FALSE(ed25519_verify(ff_key, msg(), sig()));
    CHECK_FALSE(ed25519_verify(ff_key, msg(), ff_sig));
}

TEST_CASE("Ed25519: dluga wiadomosc i puste spany", "[fast][ed25519][edge]") {
    const std::vector<std::uint8_t> big(1'000'000, 0x5A);
    CHECK_FALSE(ed25519_verify(pub(), big, sig()));
    CHECK_FALSE(ed25519_verify(pub(), std::span<const std::uint8_t>{}, sig()));
    CHECK_FALSE(ed25519_verify(std::span<const std::uint8_t>{}, std::span<const std::uint8_t>{},
                               std::span<const std::uint8_t>{}));
}
