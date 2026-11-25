// Wektory: NIST FIPS 180-4 / CAVS (SHA-256, SHA-1), RFC 1321 §A.5 (MD5).

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using namespace es::crypto;

namespace {

template <class D>
std::string hex(const D& d) {
    return to_hex(std::span<const std::uint8_t>(d.data(), d.size()));
}

}  // namespace

TEST_CASE("SHA-256: wektory NIST", "[fast][hash]") {
    CHECK(hex(sha256("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex(sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST_CASE("SHA-1: wektory NIST", "[fast][hash]") {
    CHECK(hex(sha1("")) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK(hex(sha1("abc")) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(hex(sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}

TEST_CASE("MD5: zestaw testowy RFC 1321", "[fast][hash]") {
    CHECK(hex(md5("")) == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hex(md5("a")) == "0cc175b9c0f1b6a831c399e269772661");
    CHECK(hex(md5("abc")) == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(hex(md5("message digest")) == "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK(hex(md5("abcdefghijklmnopqrstuvwxyz")) == "c3fcd3d76192e4007dfb496cca67e13b");
    CHECK(hex(md5("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")) ==
          "d174ab98d277d9f5a5611c2c9f419d9f");
    CHECK(hex(md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890")) ==
          "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE("Skroty liczone strumieniowo daja ten sam wynik co jednorazowo (milion 'a')", "[fast][hash]") {
    const std::string chunk(1000, 'a');
    Sha256 s256;
    Sha1 s1;
    for (int i = 0; i < 1000; ++i) {
        s256.update(chunk);
        s1.update(chunk);
    }
    CHECK(hex(s256.finalize()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(hex(s1.finalize()) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

TEST_CASE("Strumien o dowolnym podziale daje ten sam skrot", "[fast][hash]") {
    const std::string msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Sha256 h;
    for (std::size_t i = 0; i < msg.size(); i += 7) {
        h.update(std::string_view(msg).substr(i, 7));
    }
    h.update(std::span<const std::uint8_t>{});  // pusta porcja jest dozwolona
    CHECK(hex(h.finalize()) == hex(sha256(msg)));
}

TEST_CASE("Hasher: przenoszenie i uzycie po finalize", "[fast][hash]") {
    Sha256 a;
    a.update("ab");
    Sha256 b = std::move(a);
    b.update("c");
    const auto d = b.finalize();
    CHECK(hex(d) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_THROWS_AS(b.update("x"), std::logic_error);
    CHECK_THROWS_AS(b.finalize(), std::logic_error);
    CHECK_THROWS_AS(a.update("x"), std::logic_error);  // obiekt po przeniesieniu
}

TEST_CASE("Rozmiary skrotow", "[fast][hash]") {
    STATIC_REQUIRE(Sha256Digest{}.size() == 32);
    STATIC_REQUIRE(Sha1Digest{}.size() == 20);
    STATIC_REQUIRE(Md5Digest{}.size() == 16);
}
