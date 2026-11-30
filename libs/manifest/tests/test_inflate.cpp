// R3-04: inflate z limitem i weryfikacja chunka.
#include "es/manifest/inflate.hpp"

#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <string>
#include <vector>

using namespace es::manifest;

namespace {

std::vector<std::uint8_t> deflate_bytes(std::string_view data, int level = 6) {
    uLongf len = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> out(len);
    REQUIRE(compress2(out.data(), &len, reinterpret_cast<const Bytef*>(data.data()),  // NOLINT
                      static_cast<uLong>(data.size()), level) == Z_OK);
    out.resize(len);
    return out;
}

template <class T>
ManifestErrc code_of(const MResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

std::string text(std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        s.push_back(static_cast<char>('a' + (i * 7) % 26));
    }
    return s;
}

}  // namespace

TEST_CASE("Inflate R3-04: dokladnie size przechodzi, size+1 i size-1 nie", "[fast][inflate]") {
    const std::string data = text(5000);
    const auto z = deflate_bytes(data);
    const auto ok = inflate_chunk(z, data.size());
    REQUIRE(ok.has_value());
    CHECK(std::string(ok->begin(), ok->end()) == data);
    CHECK(code_of(inflate_chunk(z, data.size() - 1)) == ManifestErrc::decompression_limit);
    CHECK(code_of(inflate_chunk(z, data.size() + 1)) == ManifestErrc::size_mismatch);
}

TEST_CASE("Inflate R3-04: dane za koncem strumienia, uciety strumien, uszkodzone dane", "[fast][inflate]") {
    const std::string data = text(4096);
    auto z = deflate_bytes(data);
    auto trailing = z;
    trailing.push_back(0x00);
    CHECK(code_of(inflate_chunk(trailing, data.size())) == ManifestErrc::size_mismatch);
    auto cut = z;
    cut.resize(cut.size() / 2);
    CHECK(code_of(inflate_chunk(cut, data.size())) == ManifestErrc::size_mismatch);
    auto bad = z;
    bad[bad.size() / 2] ^= 0xFFU;
    bad[bad.size() / 2 + 1] ^= 0xFFU;
    CHECK_FALSE(inflate_chunk(bad, data.size()).has_value());
    const std::vector<std::uint8_t> garbage = {0x00, 0x01, 0x02, 0x03};
    CHECK_FALSE(inflate_chunk(garbage, 4).has_value());
}

TEST_CASE("Inflate R3-04: strumien ze slownikiem jest odrzucony", "[fast][inflate]") {
    const std::string dict = "slownik-slownik-slownik";
    const std::string data = "slownik-slownik-dane";
    z_stream s{};
    REQUIRE(deflateInit(&s, 6) == Z_OK);
    REQUIRE(deflateSetDictionary(&s, reinterpret_cast<const Bytef*>(dict.data()),  // NOLINT
                                 static_cast<uInt>(dict.size())) == Z_OK);
    std::vector<std::uint8_t> out(256);
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));  // NOLINT
    s.avail_in = static_cast<uInt>(data.size());
    s.next_out = out.data();
    s.avail_out = static_cast<uInt>(out.size());
    REQUIRE(deflate(&s, Z_FINISH) == Z_STREAM_END);
    out.resize(out.size() - s.avail_out);
    deflateEnd(&s);
    CHECK(code_of(inflate_chunk(out, data.size())) == ManifestErrc::unsupported_format);
}

TEST_CASE("Inflate R3-04: bomba - maly strumien deklarujacy size, dajacy duzo wiecej", "[fast][inflate]") {
    const std::string zeros(8U * 1024U * 1024U, '\0');
    const auto bomb = deflate_bytes(zeros, 9);
    CHECK(bomb.size() < 64U * 1024U);
    CHECK(code_of(inflate_chunk(bomb, 1024)) == ManifestErrc::decompression_limit);
    CHECK(code_of(inflate_chunk(bomb, kMaxChunkSize + 1)) == ManifestErrc::limit_exceeded);
}

TEST_CASE("Inflate R3-04: dokument 64 MiB przechodzi, 64 MiB + 1 to decompression_limit", "[fast][inflate]") {
    const std::size_t limit = std::size_t{64} * 1024U * 1024U;
    const std::string exact(limit, 'x');
    const auto z_exact = deflate_bytes(exact, 9);
    const auto ok = inflate_document(z_exact);
    REQUIRE(ok.has_value());
    CHECK(ok->size() == limit);
    const std::string over(limit + 1, 'x');
    CHECK(code_of(inflate_document(deflate_bytes(over, 9))) == ManifestErrc::decompression_limit);
    // Mały limit, żeby sprawdzić granicę bez dużych buforów.
    const auto small = deflate_bytes("0123456789", 9);
    CHECK(inflate_document(small, 10).has_value());
    CHECK(code_of(inflate_document(small, 9)) == ManifestErrc::decompression_limit);
}

TEST_CASE("Weryfikacja chunka: csize, comp i SHA-256", "[fast][inflate]") {
    const std::string data = text(3000);
    const auto z = deflate_bytes(data);
    Chunk c{es::crypto::sha256(data), 0, data.size(), z.size(), es::api::ChunkCompression::zlib};
    const auto ok = verify_chunk(c, z);
    REQUIRE(ok.has_value());
    CHECK(ok->size() == data.size());

    Chunk wrong_hash = c;
    wrong_hash.sha256[0] ^= 1U;
    CHECK(code_of(verify_chunk(wrong_hash, z)) == ManifestErrc::hash_mismatch);
    Chunk wrong_csize = c;
    wrong_csize.csize += 1;
    CHECK(code_of(verify_chunk(wrong_csize, z)) == ManifestErrc::size_mismatch);

    const std::vector<std::uint8_t> raw(data.begin(), data.end());
    Chunk plain{es::crypto::sha256(data), 0, data.size(), data.size(), es::api::ChunkCompression::none};
    CHECK(verify_chunk(plain, raw).has_value());
    auto flipped = raw;
    flipped[10] ^= 1U;
    CHECK(code_of(verify_chunk(plain, flipped)) == ManifestErrc::hash_mismatch);
}
