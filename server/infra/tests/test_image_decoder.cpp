// es-imgdec w AppContainer (ADR 0020, T-65, T-66): ponowne kodowanie, limity przed dekodowaniem, izolacja.
#include "temp_dir.hpp"

#include "es/imgdec/image_decoder.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <gif_lib.h>
#include <png.h>
#include <turbojpeg.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <zlib.h>
#include <zstd.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

using namespace es::srv::infra;
using namespace es::imgdec;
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

// --- animacje: dwie klatki 60x40, czerwona (120 ms) i półprzezroczysta albo zielona w prawej połowie (250
// ms)
constexpr int kAw = 60;
constexpr int kAh = 40;

std::vector<std::uint8_t> flat(int w, int h, std::array<std::uint8_t, 4> c) {
    std::vector<std::uint8_t> px;
    for (int i = 0; i < w * h; ++i) {
        px.insert(px.end(), c.begin(), c.end());
    }
    return px;
}

std::vector<std::uint8_t> anim_webp(int loop, int frames = 2) {
    WebPAnimEncoderOptions opt;
    REQUIRE(WebPAnimEncoderOptionsInit(&opt) != 0);
    opt.anim_params.loop_count = loop;
    WebPAnimEncoder* enc = WebPAnimEncoderNew(kAw, kAh, &opt);
    WebPConfig config;
    REQUIRE(WebPConfigInit(&config) != 0);
    config.lossless = 1;
    int at = 0;
    for (int i = 0; i < frames; ++i) {
        const auto px = i % 2 == 0 ? flat(kAw, kAh, {255, 0, 0, 255}) : flat(kAw, kAh, {0, 0, 0, 0});
        WebPPicture pic;
        REQUIRE(WebPPictureInit(&pic) != 0);
        pic.use_argb = 1;
        pic.width = kAw;
        pic.height = kAh;
        REQUIRE(WebPPictureImportRGBA(&pic, px.data(), kAw * 4) != 0);
        REQUIRE(WebPAnimEncoderAdd(enc, &pic, at, &config) != 0);
        WebPPictureFree(&pic);
        at += i % 2 == 0 ? 120 : 250;
    }
    REQUIRE(WebPAnimEncoderAdd(enc, nullptr, at, nullptr) != 0);
    WebPData data;
    WebPDataInit(&data);
    REQUIRE(WebPAnimEncoderAssemble(enc, &data) != 0);
    std::vector<std::uint8_t> out(data.bytes, data.bytes + data.size);  // NOLINT(*-pointer-arithmetic)
    WebPDataClear(&data);
    WebPAnimEncoderDelete(enc);
    return out;
}

// GIF: druga klatka to prawa połowa; `NETSCAPE2.0` = bez końca.
std::vector<std::uint8_t> anim_gif(int frames) {
    std::vector<std::uint8_t> out;
    int err = 0;
    GifFileType* gif = EGifOpen(
        &out,
        [](GifFileType* g, const GifByteType* b, int n) {
            auto* v = static_cast<std::vector<std::uint8_t>*>(g->UserData);
            v->insert(v->end(), b, b + n);  // NOLINT(*-pointer-arithmetic)
            return n;
        },
        &err);
    REQUIRE(gif != nullptr);
    EGifSetGifVersion(gif, true);
    const std::array<GifColorType, 4> colors{{{255, 0, 0}, {0, 255, 0}, {0, 0, 0}, {0, 0, 0}}};
    ColorMapObject* map = GifMakeMapObject(4, colors.data());
    REQUIRE(EGifPutScreenDesc(gif, kAw, kAh, 2, 0, map) == GIF_OK);
    const std::array<unsigned char, 3> loop{1, 0, 0};
    REQUIRE(EGifPutExtensionLeader(gif, APPLICATION_EXT_FUNC_CODE) == GIF_OK);
    REQUIRE(EGifPutExtensionBlock(gif, 11, "NETSCAPE2.0") == GIF_OK);
    REQUIRE(EGifPutExtensionBlock(gif, 3, loop.data()) == GIF_OK);
    REQUIRE(EGifPutExtensionTrailer(gif) == GIF_OK);
    for (int i = 0; i < frames; ++i) {
        const GraphicsControlBlock gcb{DISPOSE_DO_NOT, false, i == 0 ? 12 : 25, NO_TRANSPARENT_COLOR};
        std::array<GifByteType, 4> ext{};
        REQUIRE(EGifGCBToExtension(&gcb, ext.data()) == 4);
        REQUIRE(EGifPutExtension(gif, GRAPHICS_EXT_FUNC_CODE, 4, ext.data()) == GIF_OK);
        const int left = i == 0 ? 0 : kAw / 2;
        REQUIRE(EGifPutImageDesc(gif, left, 0, kAw - left, kAh, false, nullptr) == GIF_OK);
        std::vector<GifPixelType> line(static_cast<std::size_t>(kAw - left),
                                       static_cast<GifPixelType>(i == 0 ? 0 : 1));
        for (int y = 0; y < kAh; ++y) {
            REQUIRE(EGifPutLine(gif, line.data(), kAw - left) == GIF_OK);
        }
    }
    GifFreeMapObject(map);
    REQUIRE(EGifCloseFile(gif, &err) == GIF_OK);
    return out;
}

void chunk(std::vector<std::uint8_t>& out, const std::string& type, const std::vector<std::uint8_t>& data) {
    const auto be = [&out](std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) {
            out.push_back(static_cast<std::uint8_t>(v >> s));
        }
    };
    be(static_cast<std::uint32_t>(data.size()));
    const std::size_t from = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    be(static_cast<std::uint32_t>(
        crc32(0, out.data() + from, static_cast<uInt>(out.size() - from))));  // NOLINT
}

// APNG składany z dwóch zwykłych PNG; druga klatka to prawa połowa, 3 odtworzenia.
std::vector<std::uint8_t> anim_png() {
    const auto idat = [](int w, std::array<std::uint8_t, 4> c) {
        const auto px = flat(w, kAh, c);
        std::vector<std::uint8_t> raw;
        for (int y = 0; y < kAh; ++y) {
            raw.push_back(0);
            const auto row = px.begin() + (static_cast<std::ptrdiff_t>(y) * w * 4);
            raw.insert(raw.end(), row, row + (static_cast<std::ptrdiff_t>(w) * 4));
        }
        uLongf size = compressBound(static_cast<uLong>(raw.size()));
        std::vector<std::uint8_t> out(size);
        REQUIRE(compress(out.data(), &size, raw.data(), static_cast<uLong>(raw.size())) == Z_OK);
        out.resize(size);
        return out;
    };
    const auto u8 = [](int v) { return static_cast<std::uint8_t>(v); };
    std::vector<std::uint8_t> out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    chunk(out, "IHDR", {0, 0, 0, u8(kAw), 0, 0, 0, u8(kAh), 8, 6, 0, 0, 0});
    chunk(out, "acTL", {0, 0, 0, 2, 0, 0, 0, 3});
    chunk(out, "fcTL",
          {0, 0, 0, 0, 0, 0, 0, u8(kAw), 0, 0, 0, u8(kAh), 0, 0, 0, 0, 0, 0, 0, 0, 0, 120, 3, 232, 0, 0});
    chunk(out, "IDAT", idat(kAw, {255, 0, 0, 255}));
    chunk(out, "fcTL", {0, 0, 0,           1, 0, 0, 0, u8(kAw / 2), 0,   0, 0,   u8(kAh), 0,
                        0, 0, u8(kAw / 2), 0, 0, 0, 0, 0,           250, 3, 232, 0,       0});
    std::vector<std::uint8_t> fdat{0, 0, 0, 2};
    const auto second = idat(kAw / 2, {0, 255, 0, 255});
    fdat.insert(fdat.end(), second.begin(), second.end());
    chunk(out, "fdAT", fdat);
    chunk(out, "IEND", {});
    return out;
}

struct Played {
    int w = 0;
    int h = 0;
    int loop = -1;
    std::vector<int> ms;
    std::vector<std::array<std::uint8_t, 4>> left;   // piksel w lewej połowie każdej klatki
    std::vector<std::array<std::uint8_t, 4>> right;  // i w prawej
};

Played play(const std::vector<std::uint8_t>& webp) {
    const WebPData data{webp.data(), webp.size()};
    WebPAnimDecoder* dec = WebPAnimDecoderNew(&data, nullptr);
    REQUIRE(dec != nullptr);
    WebPAnimInfo info{};
    REQUIRE(WebPAnimDecoderGetInfo(dec, &info) != 0);
    Played p{static_cast<int>(info.canvas_width),
             static_cast<int>(info.canvas_height),
             static_cast<int>(info.loop_count),
             {},
             {},
             {}};
    int last = 0;
    while (WebPAnimDecoderHasMoreFrames(dec) != 0) {
        std::uint8_t* px = nullptr;
        int until = 0;
        REQUIRE(WebPAnimDecoderGetNext(dec, &px, &until) != 0);
        p.ms.push_back(until - last);
        last = until;
        const auto at = [&](int x) {
            const std::uint8_t* s = px + (((static_cast<std::ptrdiff_t>(p.h / 2) * p.w) + x) * 4);  // NOLINT
            return std::array<std::uint8_t, 4>{s[0], s[1], s[2], s[3]};                             // NOLINT
        };
        p.left.push_back(at(p.w / 4));
        p.right.push_back(at(p.w * 3 / 4));
    }
    WebPAnimDecoderDelete(dec);
    return p;
}

bool red(const std::array<std::uint8_t, 4>& c) {
    return c[0] > 200 && c[1] < 60 && c[2] < 60 && c[3] == 255;
}
bool green(const std::array<std::uint8_t, 4>& c) {
    return c[0] < 60 && c[1] > 200 && c[2] < 60 && c[3] == 255;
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

TEST_CASE("es-imgdec 6c-3b: obrazek ze stanu DuckStation", "[fast][imgdec]") {
    const std::uint32_t w = 32;
    const std::uint32_t h = 24;
    const std::vector<std::uint8_t> px(std::size_t{w} * h * 4, 90);
    const auto state = [&](std::uint32_t kind, const std::vector<std::uint8_t>& data, std::uint32_t size) {
        std::vector<std::uint8_t> out(300, 0);
        std::ranges::copy(std::string_view("DUCC"), out.begin());
        std::size_t at = 180;
        for (const std::uint32_t v : {kind, w, h, size, 300U}) {
            for (int shift = 0; shift < 32; shift += 8) {
                out[at++] = static_cast<std::uint8_t>(v >> shift);
            }
        }
        out.insert(out.end(), data.begin(), data.end());
        out.insert(out.end(), 50, 7);  // dalej są dane stanu
        return out;
    };
    std::vector<std::uint8_t> packed(ZSTD_compressBound(px.size()));
    packed.resize(ZSTD_compress(packed.data(), packed.size(), px.data(), px.size(), 1));
    const auto size = static_cast<std::uint32_t>(packed.size());
    ImageDecoder dec = decoder();
    for (const auto& input : {state(2, packed, size), state(0, px, w * h * 4)}) {
        const auto img = dec.decode(input);
        REQUIRE(img.has_value());
        CHECK(img->w == 32);
        CHECK(img->h == 24);
    }
    CHECK(error_of(dec.decode(state(2, packed, size - 4))) == "invalid");
    CHECK(error_of(dec.decode(state(2, packed, 0xFFFFFFFFU))) == "invalid");
    CHECK(error_of(dec.decode(state(1, packed, size))) == "unsupported");
    CHECK(error_of(dec.decode(bytes_of("DUCC"))) == "invalid");
}

TEST_CASE("es-imgdec: limity przed dekodowaniem i odrzucenia", "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    CHECK(error_of(dec.decode(png_header_only(20000, 20000))) == "too_large");
    CHECK(error_of(dec.decode(png_header_only(9000, 9000))) == "too_large");       // 81 Mpx > 64 Mpx
    CHECK(error_of(dec.decode(bytes_of("GIF89a\x01\x00\x01\x00"))) == "invalid");  // ucięty GIF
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

TEST_CASE("es-imgdec 7-2: WebP, GIF i APNG do animowanego WebP z czasami, petla i przezroczystoscia",
          "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    DecodeRequest req;
    req.animated = true;

    const auto webp = dec.decode(anim_webp(5), req).value();
    CHECK(webp.animated);
    CHECK(webp.w == kAw);
    REQUIRE(webp.variants.size() == 1);
    Played p = play(webp.variants[0].bytes);
    CHECK(p.loop == 5);
    CHECK(p.ms == std::vector<int>{120, 250});
    REQUIRE(p.left.size() == 2);
    CHECK(red(p.left[0]));
    CHECK(p.left[1][3] == 0);  // przezroczysta klatka zostaje przezroczysta

    // Druga klatka zmienia tylko prawą połowę: lewa pochodzi z pierwszej (składanie na płótnie).
    const auto gif = dec.decode(anim_gif(2), req).value();
    p = play(gif.variants[0].bytes);
    CHECK(p.loop == 0);
    CHECK(p.ms == std::vector<int>{120, 250});
    REQUIRE(p.left.size() == 2);
    CHECK(red(p.right[0]));
    CHECK(red(p.left[1]));
    CHECK(green(p.right[1]));

    const auto apng = dec.decode(anim_png(), req).value();
    p = play(apng.variants[0].bytes);
    CHECK(p.loop == 3);
    CHECK(p.ms == std::vector<int>{120, 250});
    REQUIRE(p.left.size() == 2);
    CHECK(red(p.right[0]));
    CHECK(red(p.left[1]));
    CHECK(green(p.right[1]));

    // Zmniejszanie zachowuje proporcje, powiększania nie ma.
    req.orig_max = 30;
    const auto small = dec.decode(anim_gif(2), req).value();
    CHECK(small.w == 30);
    CHECK(small.h == 20);
    CHECK(play(small.variants[0].bytes).w == 30);
}

TEST_CASE("es-imgdec 7-2: animacja i obraz statyczny sie nie zastepuja, limity klatek", "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    for (const auto& input : {anim_webp(0), anim_gif(2), anim_png()}) {
        CHECK(error_of(dec.decode(input)) == "unsupported");
    }
    const auto one = dec.decode(anim_gif(1)).value();  // GIF z jedną klatką to zwykły obraz
    CHECK(one.w == kAw);
    CHECK_FALSE(one.animated);

    DecodeRequest req;
    req.animated = true;
    for (const auto& input : {png_bytes(), jpeg_bytes(), webp_bytes(), anim_gif(1)}) {
        CHECK(error_of(dec.decode(input, req)) == "static");
    }
    CHECK(error_of(dec.decode(bytes_of("to nie jest obraz"), req)) == "invalid");
    CHECK(error_of(dec.decode(png_header_only(9000, 9000), req)) == "too_large");
    auto cut = anim_gif(2);
    cut.resize(cut.size() / 2);
    CHECK(error_of(dec.decode(cut, req)) == "invalid");
    auto cut_png = anim_png();
    cut_png.resize(cut_png.size() - 30);
    CHECK(error_of(dec.decode(cut_png, req)) == "invalid");
    // Klatka szersza od płótna: odrzucona po nagłówku, przed dekodowaniem. `fcTL` zaczyna się po sygnaturze
    // (8), IHDR (25) i acTL (20); szerokość jest za długością, nazwą i numerem (12), CRC nie jest sprawdzane.
    auto wide = anim_png();
    wide[8 + 25 + 20 + 12 + 3] = 255;
    CHECK(error_of(dec.decode(wide, req)) == "invalid");
}

// Serwisy mają pliki urwane w połowie i kilkuminutowe: gra to, co da się odczytać, od dwóch klatek.
TEST_CASE("es-imgdec 7-29: urwana albo za dluga animacja gra poczatek", "[fast][imgdec]") {
    ImageDecoder dec = decoder();
    DecodeRequest req;
    req.animated = true;

    auto cut = anim_png();
    cut.resize(cut.size() - 12);  // bez IEND
    chunk(cut, "fcTL", {0, 0,   0, 3,
                        0, 0,   0, static_cast<std::uint8_t>(kAw),
                        0, 0,   0, static_cast<std::uint8_t>(kAh),
                        0, 0,   0, 0,
                        0, 0,   0, 0,
                        0, 120, 3, 232,
                        0, 0});
    cut.insert(cut.end(), {0, 0, 255, 0, 'f', 'd', 'A', 'T', 0, 0, 0, 4, 1, 2, 3});  // urwany w danych klatki
    const auto part = dec.decode(cut, req);
    REQUIRE(part.has_value());
    const Played p = play(part->variants[0].bytes);
    CHECK(p.ms == std::vector<int>{120, 250});
    CHECK(green(p.right[1]));

    const auto lengthy = dec.decode(anim_webp(0, 2001), req);
    REQUIRE(lengthy.has_value());
    CHECK(play(lengthy->variants[0].bytes).ms.size() <= 2000);
}

TEST_CASE("es-imgdec 7-17: tylko wydajne rdzenie, przy jednakowych wybiera system", "[fast][imgdec]") {
    CHECK(fast_cores({}) == 0);
    CHECK(fast_cores(std::array{Core{0, 0}, Core{1, 0}}) == 0);
    CHECK(fast_cores(std::array{Core{0, 1}, Core{1, 0}, Core{2, 0}, Core{3, 1}}) == 0b1001);
    CHECK(fast_cores(std::array{Core{0, 0}, Core{1, 1}, Core{2, 2}}) == 0b100);

    DWORD_PTR mine = 0;
    DWORD_PTR all = 0;
    REQUIRE(GetProcessAffinityMask(GetCurrentProcess(), &mine, &all) != 0);
    const std::uint64_t fast = fast_cores(system_cores());
    const auto got = decoder().run({}, {L"--animated", L"--probe-cores"}, 10s).value();
    CHECK(std::stoull(got.out) == (fast != 0 ? fast : mine));
}

// Odcinki koduje kilka wątków: kolejność, czasy i przezroczyste brzegi muszą przetrwać złożenie.
TEST_CASE("es-imgdec 7-17: dluga animacja zlozona z odcinkow jest zgodna ze zrodlem", "[fast][imgdec]") {
    constexpr int kFrames = 101;
    WebPAnimEncoderOptions opt;
    REQUIRE(WebPAnimEncoderOptionsInit(&opt) != 0);
    WebPAnimEncoder* enc = WebPAnimEncoderNew(kAw, kAh, &opt);
    WebPConfig config;
    REQUIRE(WebPConfigInit(&config) != 0);
    config.lossless = 1;
    int at = 0;
    std::vector<int> ms;
    for (int f = 0; f < kFrames; ++f) {
        // Nieprzezroczysta jest na zmianę tylko lewa i tylko prawa połowa; jasność rośnie z numerem klatki.
        std::vector<std::uint8_t> px(static_cast<std::size_t>(kAw) * kAh * 4, 0);
        for (int y = 0; y < kAh; ++y) {
            for (int x = 0; x < kAw; ++x) {
                if ((x < kAw / 2) == (f % 2 == 0)) {
                    const std::size_t i = ((static_cast<std::size_t>(y) * kAw) + x) * 4;
                    px[i] = px[i + 1] = px[i + 2] = static_cast<std::uint8_t>(20 + (f * 2));
                    px[i + 3] = 255;
                }
            }
        }
        WebPPicture pic;
        REQUIRE(WebPPictureInit(&pic) != 0);
        pic.use_argb = 1;
        pic.width = kAw;
        pic.height = kAh;
        REQUIRE(WebPPictureImportRGBA(&pic, px.data(), kAw * 4) != 0);
        REQUIRE(WebPAnimEncoderAdd(enc, &pic, at, &config) != 0);
        WebPPictureFree(&pic);
        ms.push_back(20 + (f % 7));
        at += ms.back();
    }
    REQUIRE(WebPAnimEncoderAdd(enc, nullptr, at, nullptr) != 0);
    WebPData data;
    WebPDataInit(&data);
    REQUIRE(WebPAnimEncoderAssemble(enc, &data) != 0);
    const std::vector<std::uint8_t> src(data.bytes, data.bytes + data.size);  // NOLINT(*-pointer-arithmetic)
    WebPDataClear(&data);
    WebPAnimEncoderDelete(enc);

    DecodeRequest req;
    req.animated = true;
    const Played p = play(decoder().decode(src, req).value().variants[0].bytes);
    CHECK(p.ms == ms);
    REQUIRE(p.left.size() == kFrames);
    for (std::size_t f = 0; f < p.left.size(); ++f) {
        INFO("klatka " << f);
        const auto& on = f % 2 == 0 ? p.left[f] : p.right[f];
        const auto& off = f % 2 == 0 ? p.right[f] : p.left[f];
        CHECK(off[3] == 0);
        CHECK(on[3] == 255);
        CHECK(std::abs(static_cast<int>(on[0]) - static_cast<int>(20 + (f * 2))) <= 4);
    }
}
