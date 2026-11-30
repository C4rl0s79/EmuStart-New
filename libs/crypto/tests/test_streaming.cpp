// Skróty strumieniowe przy podziale danych na kawałki o różnych granicach muszą dać wynik identyczny
// z liczonym jednorazowo (R2-03; SHA-256, SHA-1, MD5, CRC32).

#include "es/crypto/crc32.hpp"
#include "es/crypto/hash.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

using namespace es::crypto;

namespace {

std::vector<std::uint8_t> pseudo_random(std::size_t n, std::uint32_t seed) {
    std::vector<std::uint8_t> out(n);
    std::uint32_t s = seed;
    for (auto& b : out) {
        s = s * 1664525u + 1013904223u;
        b = static_cast<std::uint8_t>(s >> 24);
    }
    return out;
}

struct Digests {
    Sha256Digest s256;
    Sha1Digest s1;
    Md5Digest m5;
    std::uint32_t crc;
    bool operator==(const Digests&) const = default;
};

Digests one_shot(std::span<const std::uint8_t> data) {
    return {sha256(data), sha1(data), md5(data), crc32(data)};
}

// `cuts` to niemalejące pozycje podziału; puste kawałki (powtórzone pozycje) są celowo dozwolone.
Digests chunked(std::span<const std::uint8_t> data, const std::vector<std::size_t>& cuts) {
    Sha256 a;
    Sha1 b;
    Md5 c;
    Crc32 d;
    std::size_t pos = 0;
    auto feed = [&](std::size_t end) {
        const auto part = data.subspan(pos, end - pos);
        a.update(part);
        b.update(part);
        c.update(part);
        d.update(part);
        pos = end;
    };
    for (const std::size_t cut : cuts) {
        feed(cut);
    }
    feed(data.size());
    return {a.finalize(), b.finalize(), c.finalize(), d.value()};
}

}  // namespace

TEST_CASE("Strumien: stale rozmiary kawalkow wokol granic bloku 64 B", "[fast][hash][streaming]") {
    const auto data = pseudo_random(10007, 1);
    const Digests expected = one_shot(data);
    for (const std::size_t step : {1u,   2u,   3u,   7u,   55u,  56u,   57u,   63u,    64u,    65u,   119u,
                                   120u, 121u, 127u, 128u, 129u, 1000u, 4096u, 10006u, 10007u, 20000u}) {
        INFO("rozmiar kawalka: " << step);
        std::vector<std::size_t> cuts;
        for (std::size_t p = step; p < data.size(); p += step) {
            cuts.push_back(p);
        }
        CHECK(chunked(data, cuts) == expected);
    }
}

TEST_CASE("Strumien: podzial w kazdym punkcie dla dlugosci wokol granic dopelnienia",
          "[fast][hash][streaming]") {
    // Dla długości 0..200 (w tym 55/56/63/64/65/119/120/127/128) dzielimy na dwa kawałki w każdym punkcie.
    const auto all = pseudo_random(200, 2);
    for (std::size_t len = 0; len <= all.size(); ++len) {
        const std::span<const std::uint8_t> data(all.data(), len);
        const Digests expected = one_shot(data);
        for (std::size_t cut = 0; cut <= len; ++cut) {
            INFO("dlugosc: " << len << " podzial: " << cut);
            REQUIRE(chunked(data, {cut}) == expected);
        }
    }
}

TEST_CASE("Strumien: losowe granice, w tym puste kawalki", "[fast][hash][streaming]") {
    const auto data = pseudo_random(5000, 3);
    const Digests expected = one_shot(data);
    std::uint32_t s = 99;
    for (int iter = 0; iter < 200; ++iter) {
        std::vector<std::size_t> cuts;
        s = s * 1664525u + 1013904223u;
        const unsigned count = (s >> 24) % 20;
        for (unsigned i = 0; i < count; ++i) {
            s = s * 1664525u + 1013904223u;
            cuts.push_back((s >> 8) % (data.size() + 1));
        }
        std::sort(cuts.begin(), cuts.end());
        INFO("iteracja " << iter << ", " << cuts.size() << " podzialow");
        REQUIRE(chunked(data, cuts) == expected);
    }
}

TEST_CASE("Strumien: bajty 0x00 i 0xFF oraz dane wieksze niz 2 MiB", "[fast][hash][streaming]") {
    for (const std::uint8_t fill : {std::uint8_t{0x00}, std::uint8_t{0xFF}}) {
        const std::vector<std::uint8_t> data(2 * 1024 * 1024 + 13, fill);
        const Digests expected = one_shot(data);
        CHECK(chunked(data, {1, 64, 65, 1'000'000, 1'048'576, 2'097'152}) == expected);
        CHECK(chunked(data, {data.size() - 1}) == expected);
    }
}

TEST_CASE("Md5 strumieniowo: milion 'a'", "[fast][hash][streaming]") {
    // Wartość kontrolna MD5 dla 10^6 znaków 'a' (7707d6ae4e027c70eea2a935c2296f21).
    const std::vector<std::uint8_t> chunk(1000, 'a');
    Md5 m;
    for (int i = 0; i < 1000; ++i) {
        m.update(chunk);
    }
    const auto d = m.finalize();
    const std::vector<std::uint8_t> expected = {0x77, 0x07, 0xd6, 0xae, 0x4e, 0x02, 0x7c, 0x70,
                                                0xee, 0xa2, 0xa9, 0x35, 0xc2, 0x29, 0x6f, 0x21};
    CHECK(std::vector<std::uint8_t>(d.begin(), d.end()) == expected);
}

TEST_CASE("Crc32: strumien dzielony w kazdym punkcie i reset", "[fast][hash][streaming]") {
    const auto data = pseudo_random(300, 4);
    const std::uint32_t expected = crc32(data);
    for (std::size_t cut = 0; cut <= data.size(); ++cut) {
        Crc32 c;
        c.update(std::span<const std::uint8_t>(data.data(), cut));
        c.update(std::span<const std::uint8_t>(data.data() + cut, data.size() - cut));
        REQUIRE(c.value() == expected);
    }
    Crc32 c;
    c.update(data);
    c.reset();
    c.update(data);
    CHECK(c.value() == expected);
}
