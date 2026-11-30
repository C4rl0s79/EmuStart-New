#include "es/crypto/crc32.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using es::crypto::Crc32;
using es::crypto::crc32;

TEST_CASE("CRC32: znane wartosci", "[fast][crc32]") {
    CHECK(crc32("") == 0x00000000u);
    CHECK(crc32("a") == 0xE8B7BE43u);
    CHECK(crc32("abc") == 0x352441C2u);
    CHECK(crc32("123456789") == 0xCBF43926u);  // wartość kontrolna CRC-32/ISO-HDLC
    CHECK(crc32("The quick brown fox jumps over the lazy dog") == 0x414FA339u);
    CHECK(crc32("message digest") == 0x20159D7Fu);
}

TEST_CASE("CRC32 strumieniowo", "[fast][crc32]") {
    Crc32 c;
    c.update("1234").update("5").update("6789");
    CHECK(c.value() == 0xCBF43926u);
    CHECK(c.value() == 0xCBF43926u);  // value() nie zmienia stanu
    c.reset();
    CHECK(c.value() == 0u);
    c.update("abc");
    CHECK(c.value() == 0x352441C2u);
}
