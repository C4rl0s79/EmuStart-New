// Wektory: AES-256-GCM z „The Galois/Counter Mode of Operation” (McGrew, Viega), przypadki 13, 14 i 16;
// Argon2id z RFC 9106 §5.3.

#include "es/crypto/aead.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

using namespace es::crypto;

namespace {

std::vector<std::uint8_t> bytes(const std::string& hex) {
    return from_hex(hex).value();
}

struct Vector {
    const char* key;
    const char* nonce;
    const char* aad;
    const char* plain;
    const char* data;
    const char* tag;
};

const Vector kVectors[] = {
    {"0000000000000000000000000000000000000000000000000000000000000000", "000000000000000000000000", "", "",
     "", "530f8afbc74536b9a963b4f1c4cb738b"},
    {"0000000000000000000000000000000000000000000000000000000000000000", "000000000000000000000000", "",
     "00000000000000000000000000000000", "cea7403d4d606b6e074ec5d3baf39d18",
     "d0d1c8a799996bf0265b98b5d48ab919"},
    {"feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
     "feedfacedeadbeeffeedfacedeadbeefabaddad2",
     "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf"
     "5"
     "aa0de657ba637b39",
     "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838c5f61e6"
     "3"
     "93ba7a0abcc9f662",
     "76fc6ece0f4e1768cddf8853bb2d551b"},
};

SecretKey key_of(const char* hex) {
    SecretKey key;
    std::ranges::copy(bytes(hex), key.bytes.begin());
    return key;
}

Sealed sealed_of(const Vector& v) {
    Sealed s;
    std::ranges::copy(bytes(v.nonce), s.nonce.begin());
    std::ranges::copy(bytes(v.tag), s.tag.begin());
    s.data = bytes(v.data);
    return s;
}

}  // namespace

TEST_CASE("AEAD: znane wektory AES-256-GCM", "[fast][aead]") {
    for (const Vector& v : kVectors) {
        INFO(v.tag);
        const auto plain = aead_open(key_of(v.key), bytes(v.aad), sealed_of(v));
        REQUIRE(plain);
        CHECK(*plain == bytes(v.plain));
    }
}

TEST_CASE("AEAD: zapis i odczyt, za kazdym razem inny nonce", "[fast][aead]") {
    const Vector& v = kVectors[2];
    const auto aad = bytes(v.aad);
    const auto a = aead_seal(key_of(v.key), aad, bytes(v.plain));
    const auto b = aead_seal(key_of(v.key), aad, bytes(v.plain));
    REQUIRE((a && b));
    CHECK(a->nonce != b->nonce);
    CHECK(a->data != b->data);
    CHECK(aead_open(key_of(v.key), aad, *a).value() == bytes(v.plain));
    CHECK(aead_open(key_of(v.key), aad, *b).value() == bytes(v.plain));
}

TEST_CASE("AEAD: zmiana dowolnej czesci jest odrzucana", "[fast][aead]") {
    const Vector& v = kVectors[2];
    const auto aad = bytes(v.aad);
    const SecretKey key = key_of(v.key);
    const auto refused = [&](const Sealed& s) {
        const auto r = aead_open(key, aad, s);
        return !r && r.error().code == es::common::Errc::crypto_failure;
    };
    Sealed bad = sealed_of(v);
    bad.data.back() ^= 1U;
    CHECK(refused(bad));
    bad = sealed_of(v);
    bad.data.pop_back();
    CHECK(refused(bad));
    bad = sealed_of(v);
    bad.tag.back() ^= 1U;
    CHECK(refused(bad));
    bad = sealed_of(v);
    bad.nonce.front() ^= 1U;
    CHECK(refused(bad));
    auto other = aad;
    other.front() ^= 1U;
    CHECK_FALSE(aead_open(key, other, sealed_of(v)));
    CHECK_FALSE(aead_open(key_of(kVectors[0].key), aad, sealed_of(v)));
}

TEST_CASE("Argon2id: wektor RFC 9106", "[fast][argon2]") {
    const std::vector<std::uint8_t> password(32, 1);
    const std::vector<std::uint8_t> salt(16, 2);
    const std::vector<std::uint8_t> secret(8, 3);
    const std::vector<std::uint8_t> ad(12, 4);
    const Argon2Cost cost{.memory_kib = 32, .iterations = 3, .parallelism = 4};
    const auto key = argon2id(password, salt, cost, secret, ad);
    REQUIRE(key);
    CHECK(to_hex(key->bytes) == "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659");
    const auto plain = argon2id(password, salt, cost);
    REQUIRE(plain);
    CHECK(plain->bytes != key->bytes);
}
