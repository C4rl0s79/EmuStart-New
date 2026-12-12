// es-imgdec w AppContainer (ADR 0020, T-65, T-66): ponowne kodowanie, limity przed dekodowaniem, izolacja.
#include "temp_dir.hpp"

#include "es/srv/infra/image_decoder.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <png.h>
#include <turbojpeg.h>
#include <webp/decode.h>
#include <webp/encode.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <fstream>
#include <string>
#include <vector>

using namespace es::srv::infra;
namespace api = es::api;
using namespace std::chrono_literals;

namespace {

constexpr int kW = 600;
constexpr int kH = 400;

std::vector<std::uint8_t> rgba() {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kW) * kH * 4);
    for (std::size_t i = 0; i < px.size(); i += 4) {
        px[i] = static_cast<std::uint8_t>(i % 251);
        px[i + 1] = 80;
        px[i + 2] = static_cast<std::uint8_t>(i % 97);
        px[i + 3] = 255;
    }
    return px;
}

std::vector<std::uint8_t> png_bytes() {
    const auto px = rgba();
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    img.width = kW;
    img.height = kH;
    img.format = PNG_FORMAT_RGBA;
    png_alloc_size_t size = 0;
    REQUIRE(png_image_write_to_memory(&img, nullptr, &size, 0, px.data(), 0, nullptr) != 0);
    std::vector<std::uint8_t> out(size);
    REQUIRE(png_image_write_to_memory(&img, out.data(), &size, 0, px.data(), 0, nullptr) != 0);
    out.resize(size);
    return out;
}

std::vector<std::uint8_t> jpeg_bytes() {
    const auto px = rgba();
    tjhandle tj = tjInitCompress();
    unsigned char* buf = nullptr;
    unsigned long size = 0;
    REQUIRE(tjCompress2(tj, px.data(), kW, 0, kH, TJPF_RGBA, &buf, &size, TJSAMP_420, 85, 0) == 0);
    std::vector<std::uint8_t> out(buf, buf + size);  // NOLINT(*-pointer-arithmetic)
    tjFree(buf);
    tjDestroy(tj);
    return out;
}

std::vector<std::uint8_t> webp_bytes() {
    const auto px = rgba();
    std::uint8_t* buf = nullptr;
    const std::size_t size = WebPEncodeRGBA(px.data(), kW, kH, kW * 4, 80.0F, &buf);
    REQUIRE(size > 0);
    std::vector<std::uint8_t> out(buf, buf + size);  // NOLINT(*-pointer-arithmetic)
    WebPFree(buf);
    return out;
}

std::vector<std::uint8_t> bytes_of(const std::string& s) {
    return {s.begin(), s.end()};
}

// Nagłówek PNG (sygnatura + IHDR) z podanymi wymiarami, bez danych obrazu.
std::vector<std::uint8_t> png_header_only(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> b = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
                                   0,    0,   0,   13,  'I',  'H',  'D',  'R'};
    for (const std::uint32_t v : {w, h}) {
        for (int s = 24; s >= 0; s -= 8) {
            b.push_back(static_cast<std::uint8_t>(v >> s));
        }
    }
    b.insert(b.end(), {8, 6, 0, 0, 0, 0, 0, 0, 0});  // głębia, typ, kompresja, filtr, przeplot, CRC
    return b;
}

ImageDecoder decoder() {
    return ImageDecoder(ES_IMGDEC_EXE);
}

std::string error_of(const MediaResult<ReencodedImage>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().message;
}

}  // namespace

TEST_CASE("es-imgdec: PNG, JPEG i WebP kodowane ponownie do WebP, bez powiekszania", "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    for (const auto& input : {png_bytes(), jpeg_bytes(), webp_bytes()}) {
        DecodeRequest req;
        req.widths = {api::MediaVariant::w256, api::MediaVariant::w1024};
        const auto img = dec.decode(input, req);
        REQUIRE(img.has_value());
        CHECK(img->mime == "image/webp");
        CHECK(img->w == kW);
        CHECK(img->h == kH);
        CHECK(img->source_sha256 == es::crypto::sha256(std::span<const std::uint8_t>(input)));
        REQUIRE(img->variants.size() == 2);  // w1024 szersze niż źródło: pominięte
        CHECK(img->variants[0].variant == api::MediaVariant::orig);
        CHECK(img->variants[1].variant == api::MediaVariant::w256);
        int w = 0;
        int h = 0;
        REQUIRE(WebPGetInfo(img->variants[1].bytes.data(), img->variants[1].bytes.size(), &w, &h) != 0);
        CHECK(w == 256);
        CHECK(h == 171);
    }
    // orig zmniejszany po dłuższym boku.
    DecodeRequest small;
    small.orig_max = 300;
    const auto img = dec.decode(png_bytes(), small).value();
    CHECK(img.w == 300);
    CHECK(img.h == 200);

    // Wynik przechodzi do magazynu grafik.
    const testing::TempDir dir;
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    MediaStore store(dir.path() / "media", db);
    CHECK(store.add(img).has_value());
}

TEST_CASE("es-imgdec: limity przed dekodowaniem i odrzucenia", "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    CHECK(error_of(dec.decode(png_header_only(20000, 20000))) == "too_large");
    CHECK(error_of(dec.decode(png_header_only(9000, 9000))) == "too_large");  // 81 Mpx > 64 Mpx
    CHECK(error_of(dec.decode(bytes_of("GIF89a\x01\x00\x01\x00"))) == "unsupported");
    CHECK(error_of(dec.decode(bytes_of("to nie jest obraz"))) == "invalid");
    CHECK(error_of(dec.decode({})) == "invalid");
    std::vector<std::uint8_t> big(std::size_t{16} << 20U, 0);
    big.push_back(0);
    CHECK(error_of(dec.decode(big)) == "too_large");
}

TEST_CASE("es-imgdec: AppContainer bez sieci i bez plikow uzytkownika, zawieszony proces zabity",
          "[fast][imgdec]") {
    ImageDecoder dec = decoder();

    WSADATA wsa;
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(listener != INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);  // NOLINT
    REQUIRE(listen(listener, 1) == 0);
    int len = sizeof addr;
    REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len) == 0);  // NOLINT
    const std::wstring target = L"127.0.0.1:" + std::to_wstring(ntohs(addr.sin_port));
    const auto net_run = dec.run({}, {L"--probe-network", target}, 10s);
    INFO("es-imgdec: " << (net_run ? std::string("ok") : net_run.error().message));  // flaka na CI z ASan
    REQUIRE(net_run.has_value());
    const auto& net = *net_run;
    closesocket(listener);
    WSACleanup();
    CHECK(net.exit_code == 0);
    CHECK(net.out.find(R"("probe":"denied")") != std::string::npos);

    const testing::TempDir dir;
    const auto secret = dir.file("prywatne.txt");
    std::ofstream(secret) << "tajne";
    const auto file = dec.run({}, {L"--probe-file", secret.native()}, 10s).value();
    CHECK(file.out.find(R"("probe":"denied")") != std::string::npos);

    const auto hang = dec.run({}, {L"--probe-hang"}, 300ms).value();
    CHECK(hang.timed_out);
}
