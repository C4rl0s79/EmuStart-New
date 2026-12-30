// es-imgdec: dekodowanie grafik z internetu w osobnym, izolowanym procesie (ADR 0020, THREAT-MODEL T-65,
// T-66). Wejście: bajty obrazu na stdin. Wyjście na stdout: wiersz JSON z wymiarami i listą wariantów, potem
// bajty wariantów (zawsze ponownie kodowany WebP). Błąd: wiersz {"error":"..."} i kod wyjścia 2. Proces nie
// otwiera plików ani sieci; uruchamia go `ImageDecoder` w AppContainer bez uprawnień, z Job Object i limitem
// czasu. Z `--animated` wejściem jest animacja (WebP, GIF, APNG), a wyjściem jeden animowany WebP; klatki są
// dekodowane po kolei i kodowane odcinkami w kilku wątkach, nigdy wszystkie naraz w pamięci.
#include "es/common/version.hpp"

#include <gif_lib.h>
#include <png.h>
#include <turbojpeg.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <zlib.h>
#include <zstd.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifdef __ANDROID__
#include <jni.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace {

constexpr std::size_t kMaxInput = std::size_t{16} << 20U;       // T-65: 16 MB
constexpr std::uint64_t kMaxPixels = std::uint64_t{64} << 20U;  // T-65: 64 Mpx przed dekodowaniem
constexpr int kMaxSide = 16384;
constexpr float kQuality = 90.0F;
// Animacje: większe pliki, ale mniejsze płótno (dwa płótna RGBA dekodera i kodera w limicie pamięci procesu).
constexpr std::size_t kMaxAnimInput = std::size_t{96} << 20U;
constexpr std::uint64_t kMaxAnimCanvas = std::uint64_t{16} << 20U;
// Suma pikseli wszystkich klatek: 1000 klatek 1080p (tła SteamGridDB mają po 600 klatek 1920x620).
constexpr std::uint64_t kMaxAnimPixels = std::uint64_t{2048} << 20U;
constexpr int kMaxFrames = 2000;
constexpr float kAnimQuality = 80.0F;

struct Failure {
    const char* code;  // invalid | too_large | unsupported | static | internal
};

[[noreturn]] void fail(const char* code) {
    throw Failure{code};
}

struct Image {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba;
};

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24U) | (std::uint32_t{p[1]} << 16U) | (std::uint32_t{p[2]} << 8U) | p[3];
}

void check_dims(std::uint64_t w, std::uint64_t h) {
    if (w == 0 || h == 0) {
        fail("invalid");
    }
    if (w > kMaxSide || h > kMaxSide || w * h > kMaxPixels) {
        fail("too_large");
    }
}

// ------------------------------------------------------------------------------------------------- PNG
// Wymiary z IHDR i wykrycie APNG (`acTL` przed `IDAT`) bez dekodowania.
void png_header(const std::vector<std::uint8_t>& in) {
    std::size_t pos = 8;
    bool ihdr = false;
    while (pos + 8 <= in.size()) {
        const std::uint32_t len = be32(&in[pos]);
        const std::string_view type(reinterpret_cast<const char*>(&in[pos + 4]), 4);  // NOLINT
        if (len > in.size() - pos - 8) {
            fail("invalid");
        }
        if (!ihdr) {
            if (type != "IHDR" || len < 8) {
                fail("invalid");
            }
            check_dims(be32(&in[pos + 8]), be32(&in[pos + 12]));
            ihdr = true;
        } else if (type == "acTL") {
            fail("unsupported");  // animacja bez `--animated`
        } else if (type == "IDAT") {
            return;
        }
        pos += std::size_t{len} + 12;
    }
    fail("invalid");
}

Image decode_png(const std::vector<std::uint8_t>& in) {
    png_header(in);
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    if (png_image_begin_read_from_memory(&img, in.data(), in.size()) == 0) {
        fail("invalid");
    }
    check_dims(img.width, img.height);
    img.format = PNG_FORMAT_RGBA;
    Image out{static_cast<int>(img.width), static_cast<int>(img.height), {}};
    out.rgba.resize(PNG_IMAGE_SIZE(img));
    if (png_image_finish_read(&img, nullptr, out.rgba.data(), 0, nullptr) == 0) {
        png_image_free(&img);
        fail("invalid");
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ JPEG
Image decode_jpeg(const std::vector<std::uint8_t>& in) {
    const std::unique_ptr<void, int (*)(tjhandle)> tj(tjInitDecompress(), tjDestroy);
    if (!tj) {
        fail("internal");
    }
    int w = 0;
    int h = 0;
    int subsamp = 0;
    int colorspace = 0;
    if (tjDecompressHeader3(tj.get(), in.data(), static_cast<unsigned long>(in.size()), &w, &h, &subsamp,
                            &colorspace) != 0) {
        fail("invalid");
    }
    check_dims(static_cast<std::uint64_t>(w), static_cast<std::uint64_t>(h));
    Image out{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4)};
    if (tjDecompress2(tj.get(), in.data(), static_cast<unsigned long>(in.size()), out.rgba.data(), w, 0, h,
                      TJPF_RGBA, 0) != 0) {
        fail("invalid");
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ WebP
Image decode_webp(const std::vector<std::uint8_t>& in) {
    WebPBitstreamFeatures f{};
    if (WebPGetFeatures(in.data(), in.size(), &f) != VP8_STATUS_OK) {
        fail("invalid");
    }
    check_dims(static_cast<std::uint64_t>(f.width), static_cast<std::uint64_t>(f.height));
    if (f.has_animation != 0) {
        fail("unsupported");  // animacja bez `--animated`
    }
    Image out{f.width, f.height,
              std::vector<std::uint8_t>(static_cast<std::size_t>(f.width) *
                                        static_cast<std::size_t>(f.height) * 4)};
    if (WebPDecodeRGBAInto(in.data(), in.size(), out.rgba.data(), out.rgba.size(), f.width * 4) == nullptr) {
        fail("invalid");
    }
    return out;
}

bool has_sig(const std::vector<std::uint8_t>& in, std::string_view sig, std::size_t at = 0) {
    return in.size() >= at + sig.size() &&
           std::string_view(reinterpret_cast<const char*>(in.data()) + at, sig.size()) == sig;  // NOLINT
}

// ---------------------------------------------------------------------------------------------- animacje
// Odbiorca pełnych klatek (całe płótno) i czasu ich trwania w ms.
using FrameSink = std::function<void(const Image& canvas, int ms)>;

enum class Dispose { keep, clear, previous };

struct Patch {
    int x = 0;
    int y = 0;
    int ms = 0;
    bool over = true;  // nakładanie z przezroczystością; false = zastąpienie prostokąta
    Dispose dispose = Dispose::keep;
    Image img;
};

void check_canvas(std::uint64_t w, std::uint64_t h) {
    check_dims(w, h);
    if (w * h > kMaxAnimCanvas) {
        fail("too_large");
    }
}

// Składanie klatek GIF i APNG na płótnie (WebP składa libwebpdemux).
class Compositor {
public:
    Compositor(int w, int h, const FrameSink& sink) : sink_(sink) {
        check_canvas(static_cast<std::uint64_t>(w), static_cast<std::uint64_t>(h));
        canvas_ = Image{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4)};
    }

    void add(const Patch& p) {
        if (p.x < 0 || p.y < 0 || p.img.w > canvas_.w - p.x || p.img.h > canvas_.h - p.y) {
            fail("invalid");
        }
        std::vector<std::uint8_t> before;
        if (p.dispose == Dispose::previous) {
            before = canvas_.rgba;
        }
        for (int y = 0; y < p.img.h; ++y) {
            const std::uint8_t* src = p.img.rgba.data() + (static_cast<std::size_t>(y) * p.img.w * 4);
            std::uint8_t* dst = at(p.x, p.y + y);
            for (int x = 0; x < p.img.w; ++x, src += 4, dst += 4) {
                blend(src, dst, p.over);
            }
        }
        sink_(canvas_, p.ms);
        if (p.dispose == Dispose::previous) {
            canvas_.rgba = std::move(before);
        } else if (p.dispose == Dispose::clear) {
            for (int y = 0; y < p.img.h; ++y) {
                std::memset(at(p.x, p.y + y), 0, static_cast<std::size_t>(p.img.w) * 4);
            }
        }
    }

private:
    std::uint8_t* at(int x, int y) {
        return canvas_.rgba.data() + (((static_cast<std::size_t>(y) * canvas_.w) + x) * 4);
    }

    static void blend(const std::uint8_t* src, std::uint8_t* dst, bool over) {
        const unsigned a = src[3];
        if (!over || a == 255) {
            std::memcpy(dst, src, 4);
        } else if (a != 0) {
            const unsigned back = dst[3] * (255 - a) / 255;
            const unsigned out = a + back;
            for (int c = 0; c < 3; ++c) {
                dst[c] = static_cast<std::uint8_t>(((src[c] * a) + (dst[c] * back)) / out);
            }
            dst[3] = static_cast<std::uint8_t>(out);
        }
    }

    Image canvas_;
    const FrameSink& sink_;
};

struct GifInput {
    const std::vector<std::uint8_t>* bytes;
    std::size_t pos;
};

int gif_read(GifFileType* gif, GifByteType* out, int n) {
    auto* in = static_cast<GifInput*>(gif->UserData);
    const std::size_t take = std::min(static_cast<std::size_t>(std::max(n, 0)), in->bytes->size() - in->pos);
    std::memcpy(out, in->bytes->data() + in->pos, take);
    in->pos += take;
    return static_cast<int>(take);
}

Image gif_image(GifFileType* gif, int transparent) {
    const GifImageDesc& d = gif->Image;
    check_dims(static_cast<std::uint64_t>(std::max(d.Width, 0)),
               static_cast<std::uint64_t>(std::max(d.Height, 0)));
    const ColorMapObject* map = d.ColorMap != nullptr ? d.ColorMap : gif->SColorMap;
    if (map == nullptr || d.Left < 0 || d.Top < 0 || d.Width > gif->SWidth - d.Left ||
        d.Height > gif->SHeight - d.Top) {
        fail("invalid");
    }
    Image img{d.Width, d.Height, std::vector<std::uint8_t>(static_cast<std::size_t>(d.Width) * d.Height * 4)};
    std::vector<GifPixelType> line(static_cast<std::size_t>(d.Width));
    const auto read_row = [&](int y) {
        if (DGifGetLine(gif, line.data(), d.Width) != GIF_OK) {
            fail("invalid");
        }
        std::uint8_t* dst = img.rgba.data() + (static_cast<std::size_t>(y) * d.Width * 4);
        for (const GifPixelType px : line) {
            if (px != transparent && px < map->ColorCount) {
                const GifColorType& c = map->Colors[px];
                dst[0] = c.Red;
                dst[1] = c.Green;
                dst[2] = c.Blue;
                dst[3] = 255;
            }
            dst += 4;
        }
    };
    if (d.Interlace) {
        static constexpr int kPasses[][2] = {{0, 8}, {4, 8}, {2, 4}, {1, 2}};
        for (const auto& [first, step] : kPasses) {
            for (int y = first; y < d.Height; y += step) {
                read_row(y);
            }
        }
    } else {
        for (int y = 0; y < d.Height; ++y) {
            read_row(y);
        }
    }
    return img;
}

// Zwraca liczbę odtworzeń (0 = bez końca), jak WebP.
int decode_gif(const std::vector<std::uint8_t>& in, const FrameSink& sink) {
    GifInput input{&in, 0};
    int err = 0;
    const auto close = [](GifFileType* g) { (void)DGifCloseFile(g, nullptr); };
    const std::unique_ptr<GifFileType, decltype(close)> gif(DGifOpen(&input, gif_read, &err), close);
    if (!gif) {
        fail("invalid");
    }
    Compositor canvas(gif->SWidth, gif->SHeight, sink);
    int plays = 1;
    int frames = 0;
    GraphicsControlBlock gcb{DISPOSAL_UNSPECIFIED, false, 0, NO_TRANSPARENT_COLOR};
    for (;;) {
        GifRecordType type = UNDEFINED_RECORD_TYPE;
        if (DGifGetRecordType(gif.get(), &type) != GIF_OK) {
            fail("invalid");
        }
        if (type == TERMINATE_RECORD_TYPE) {
            break;
        }
        if (type == IMAGE_DESC_RECORD_TYPE) {
            if (DGifGetImageDesc(gif.get()) != GIF_OK) {
                fail("invalid");
            }
            Patch p;
            p.x = gif->Image.Left;
            p.y = gif->Image.Top;
            p.ms = gcb.DelayTime * 10;
            p.dispose = gcb.DisposalMode == DISPOSE_BACKGROUND ? Dispose::clear
                        : gcb.DisposalMode == DISPOSE_PREVIOUS ? Dispose::previous
                                                               : Dispose::keep;
            p.img = gif_image(gif.get(), gcb.TransparentColor);
            canvas.add(p);
            ++frames;
            gcb = GraphicsControlBlock{DISPOSAL_UNSPECIFIED, false, 0, NO_TRANSPARENT_COLOR};
        } else if (type == EXTENSION_RECORD_TYPE) {
            int code = 0;
            GifByteType* ext = nullptr;  // [0] = długość bloku
            if (DGifGetExtension(gif.get(), &code, &ext) != GIF_OK) {
                fail("invalid");
            }
            if (code == GRAPHICS_EXT_FUNC_CODE && ext != nullptr) {
                (void)DGifExtensionToGCB(ext[0], ext + 1, &gcb);
            }
            bool loop =
                code == APPLICATION_EXT_FUNC_CODE && ext != nullptr && ext[0] == 11 &&
                std::string_view(reinterpret_cast<const char*>(ext + 1), 11) == "NETSCAPE2.0";  // NOLINT
            while (ext != nullptr) {
                if (DGifGetExtensionNext(gif.get(), &ext) != GIF_OK) {
                    fail("invalid");
                }
                if (loop && ext != nullptr && ext[0] >= 3 && ext[1] == 1) {
                    const int repeats = ext[2] | (ext[3] << 8);
                    plays = repeats == 0 ? 0 : std::min(repeats + 1, 65535);
                    loop = false;
                }
            }
        }
    }
    if (frames == 0) {
        fail("invalid");
    }
    return plays;
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) {
        out.push_back(static_cast<std::uint8_t>(v >> s));
    }
}

void put_chunk(std::vector<std::uint8_t>& out, std::string_view type, std::span<const std::uint8_t> data) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t from = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    put32(out, static_cast<std::uint32_t>(crc32(0, out.data() + from, static_cast<uInt>(out.size() - from))));
}

// Każda klatka APNG to osobny strumień PNG z wymiarami z `fcTL`: składana jest z niej zwykła kopia PNG i
// dekodowana tą samą drogą co obraz statyczny (bez łatanej wersji libpng).
int decode_apng(const std::vector<std::uint8_t>& in, const FrameSink& sink) {
    std::vector<std::uint8_t> ihdr;
    std::vector<std::uint8_t> shared;  // PLTE, tRNS i opis kolorów, wspólne dla klatek
    std::vector<std::uint8_t> data;    // IDAT bieżącej klatki
    std::optional<Compositor> canvas;
    std::optional<Patch> frame;
    int plays = 0;
    int frames = 0;
    bool animated = false;
    const auto flush = [&] {
        if (!frame) {
            return;
        }
        if (data.empty()) {
            fail("invalid");
        }
        std::vector<std::uint8_t> png(in.begin(), in.begin() + 8);
        std::vector<std::uint8_t> head;
        put32(head, static_cast<std::uint32_t>(frame->img.w));
        put32(head, static_cast<std::uint32_t>(frame->img.h));
        head.insert(head.end(), ihdr.begin() + 8, ihdr.end());
        put_chunk(png, "IHDR", head);
        png.insert(png.end(), shared.begin(), shared.end());
        put_chunk(png, "IDAT", data);
        put_chunk(png, "IEND", {});
        frame->img = decode_png(png);
        canvas->add(*frame);
        ++frames;
        frame.reset();
        data.clear();
    };
    for (std::size_t pos = 8; pos + 12 <= in.size();) {
        const std::uint32_t len = be32(&in[pos]);
        if (len > in.size() - pos - 12) {
            fail("invalid");
        }
        const std::string_view type(reinterpret_cast<const char*>(&in[pos + 4]), 4);  // NOLINT
        const std::span<const std::uint8_t> body(in.data() + pos + 8, len);
        if (ihdr.empty()) {
            if (type != "IHDR" || len != 13) {
                fail("invalid");
            }
            ihdr.assign(body.begin(), body.end());
            check_dims(be32(body.data()), be32(body.data() + 4));
            canvas.emplace(static_cast<int>(be32(body.data())), static_cast<int>(be32(body.data() + 4)),
                           sink);
        } else if (type == "acTL" && len == 8) {
            animated = true;
            plays = static_cast<int>(std::min<std::uint32_t>(be32(body.data() + 4), 65535));
        } else if (type == "fcTL" && len == 26) {
            flush();
            const std::uint8_t* f = body.data() + 4;  // za numerem kolejnym
            check_dims(be32(f), be32(f + 4));
            // Klatka poza płótnem odpada przed dekodowaniem (mały plik nie wymusza dużej pamięci).
            if (std::uint64_t{be32(f)} + be32(f + 8) > be32(ihdr.data()) ||
                std::uint64_t{be32(f + 4)} + be32(f + 12) > be32(ihdr.data() + 4)) {
                fail("invalid");
            }
            Patch p;
            p.img.w = static_cast<int>(be32(f));
            p.img.h = static_cast<int>(be32(f + 4));
            p.x = static_cast<int>(be32(f + 8));
            p.y = static_cast<int>(be32(f + 12));
            const int num = (f[16] << 8) | f[17];
            const int den = (f[18] << 8) | f[19];
            p.ms = num * 1000 / (den == 0 ? 100 : den);
            p.dispose = f[20] == 1 ? Dispose::clear : f[20] == 2 ? Dispose::previous : Dispose::keep;
            p.over = f[21] == 1;
            frame = std::move(p);
        } else if (type == "IDAT") {
            if (frame) {  // bez `fcTL` przed IDAT to obraz zastępczy spoza animacji
                data.insert(data.end(), body.begin(), body.end());
            }
        } else if (type == "fdAT") {
            if (!frame || len < 4) {
                fail("invalid");
            }
            data.insert(data.end(), body.begin() + 4, body.end());
        } else if (type == "PLTE" || type == "tRNS" || type == "gAMA" || type == "sRGB") {
            put_chunk(shared, type, body);
        } else if (type == "IEND") {
            flush();
            if (!animated) {
                fail("static");
            }
            if (frames == 0) {
                fail("invalid");
            }
            return plays;
        }
        pos += std::size_t{len} + 12;
    }
    fail("invalid");
}

int decode_webp_animation(const std::vector<std::uint8_t>& in, const FrameSink& sink) {
    WebPBitstreamFeatures f{};
    if (WebPGetFeatures(in.data(), in.size(), &f) != VP8_STATUS_OK) {
        fail("invalid");
    }
    if (f.has_animation == 0) {
        fail("static");
    }
    check_canvas(static_cast<std::uint64_t>(f.width), static_cast<std::uint64_t>(f.height));
    const WebPData data{in.data(), in.size()};
    WebPAnimDecoderOptions opt;
    if (WebPAnimDecoderOptionsInit(&opt) == 0) {
        fail("internal");
    }
    opt.use_threads = 1;
    opt.color_mode = MODE_RGBA;
    const std::unique_ptr<WebPAnimDecoder, void (*)(WebPAnimDecoder*)> dec(WebPAnimDecoderNew(&data, &opt),
                                                                           WebPAnimDecoderDelete);
    WebPAnimInfo info{};
    if (!dec || WebPAnimDecoderGetInfo(dec.get(), &info) == 0) {
        fail("invalid");
    }
    check_canvas(info.canvas_width, info.canvas_height);
    Image canvas{static_cast<int>(info.canvas_width), static_cast<int>(info.canvas_height), {}};
    int last = 0;
    while (WebPAnimDecoderHasMoreFrames(dec.get()) != 0) {
        std::uint8_t* px = nullptr;
        int until = 0;
        if (WebPAnimDecoderGetNext(dec.get(), &px, &until) == 0) {
            fail("invalid");
        }
        canvas.rgba.assign(px, px + (static_cast<std::size_t>(canvas.w) * canvas.h * 4));
        sink(canvas, until - last);
        last = until;
    }
    return static_cast<int>(std::min<std::uint32_t>(info.loop_count, 65535));
}

// ------------------------------------------------------------------------------------- stan DuckStation
// Początek pliku stanu: rodzaj kompresji, szerokość, wysokość, rozmiar i miejsce obrazu RGBA (little endian).
Image decode_duckstation(const std::vector<std::uint8_t>& in) {
    constexpr std::size_t kFields = 180;
    if (in.size() < kFields + 20) {
        fail("invalid");
    }
    const auto field = [&in](std::size_t i) {
        const std::uint8_t* p = &in[kFields + (i * 4)];
        return std::uint32_t{p[0]} | (std::uint32_t{p[1]} << 8U) | (std::uint32_t{p[2]} << 16U) |
               (std::uint32_t{p[3]} << 24U);
    };
    const std::uint32_t kind = field(0);
    const std::uint32_t w = field(1);
    const std::uint32_t h = field(2);
    const std::uint32_t size = field(3);
    const std::uint32_t at = field(4);
    check_dims(w, h);
    if (at > in.size() || size > in.size() - at) {
        fail("invalid");
    }
    Image out{static_cast<int>(w), static_cast<int>(h), std::vector<std::uint8_t>(std::size_t{w} * h * 4)};
    const std::span<const std::uint8_t> data(in.data() + at, size);
    if (kind == 0 && size == out.rgba.size()) {
        std::ranges::copy(data, out.rgba.begin());
    } else if (kind != 2) {
        fail("unsupported");
    } else if (ZSTD_decompress(out.rgba.data(), out.rgba.size(), data.data(), data.size()) !=
               out.rgba.size()) {
        fail("invalid");
    }
    for (std::size_t i = 3; i < out.rgba.size(); i += 4) {
        out.rgba[i] = 255;
    }
    return out;
}

Image decode(const std::vector<std::uint8_t>& in) {
    const auto starts = [&in](std::string_view sig, std::size_t at = 0) { return has_sig(in, sig, at); };
    if (starts("\x89PNG\r\n\x1a\n")) {
        return decode_png(in);
    }
    if (starts("DUCS") || starts("DUCC")) {
        return decode_duckstation(in);
    }
    if (starts("\xFF\xD8\xFF")) {
        return decode_jpeg(in);
    }
    if (starts("RIFF") && starts("WEBP", 8)) {
        return decode_webp(in);
    }
    if (starts("GIF8")) {
        // GIF z jedną klatką to zwykły obraz; druga klatka = animacja bez `--animated`.
        Image first;
        decode_gif(in, [&first](const Image& canvas, int) {
            if (first.w != 0) {
                fail("unsupported");
            }
            first = canvas;
        });
        return first;
    }
    fail("invalid");
}

// ------------------------------------------------------------------------------------------- warianty
struct Variant {
    std::string name;
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> webp;
};

// Wymiary wariantu: `orig` = dłuższy bok ≤ orig_max, `wNNNN` = szerokość NNNN; nigdy powiększanie.
std::optional<std::pair<int, int>> target_size(const Image& img, const std::string& name, int orig_max) {
    if (name == "orig") {
        const int longer = std::max(img.w, img.h);
        if (longer <= orig_max) {
            return std::pair{img.w, img.h};
        }
        const double k = static_cast<double>(orig_max) / longer;
        return std::pair{std::max(1, static_cast<int>(std::lround(img.w * k))),
                         std::max(1, static_cast<int>(std::lround(img.h * k)))};
    }
    const int width = std::stoi(name.substr(1));
    if (width >= img.w) {
        return std::nullopt;  // wariant szerszy niż źródło: pomijany
    }
    const double k = static_cast<double>(width) / img.w;
    return std::pair{width, std::max(1, static_cast<int>(std::lround(img.h * k)))};
}

std::vector<std::uint8_t> encode_picture(WebPPicture& pic, const WebPConfig& config) {
    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &writer;
    const int ok = WebPEncode(&config, &pic);
    std::vector<std::uint8_t> out(writer.mem, writer.mem + writer.size);  // NOLINT(*-pointer-arithmetic)
    WebPMemoryWriterClear(&writer);
    if (ok == 0) {
        fail("internal");
    }
    return out;
}

std::vector<std::uint8_t> encode(const Image& img, int w, int h) {
    WebPConfig config;
    WebPPicture pic;
    if (WebPConfigInit(&config) == 0 || WebPPictureInit(&pic) == 0) {
        fail("internal");
    }
    config.quality = kQuality;
    pic.use_argb = 1;
    pic.width = img.w;
    pic.height = img.h;
    const std::unique_ptr<WebPPicture, void (*)(WebPPicture*)> guard(&pic, WebPPictureFree);
    if (WebPPictureImportRGBA(&pic, img.rgba.data(), img.w * 4) == 0) {
        fail("internal");
    }
    if ((w != img.w || h != img.h) && WebPPictureRescale(&pic, w, h) == 0) {
        fail("internal");
    }
    return encode_picture(pic, config);
}

using PicturePtr = std::unique_ptr<WebPPicture, void (*)(WebPPicture*)>;
using EncoderPtr = std::unique_ptr<WebPAnimEncoder, void (*)(WebPAnimEncoder*)>;
using MuxPtr = std::unique_ptr<WebPMux, void (*)(WebPMux*)>;

struct OwnedData {
    WebPData data{};
    OwnedData() { WebPDataInit(&data); }
    OwnedData(const OwnedData&) = delete;
    OwnedData& operator=(const OwnedData&) = delete;
    OwnedData(OwnedData&&) = delete;
    OwnedData& operator=(OwnedData&&) = delete;
    ~OwnedData() { WebPDataClear(&data); }
};

// Rdzenie przydzielone temu procesowi (`ImageDecoder` daje animacjom tylko wydajne).
int core_count() {
#ifdef _WIN32
    DWORD_PTR mine = 0;
    DWORD_PTR all = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &mine, &all) != 0 && mine != 0) {
        return std::popcount(static_cast<std::uint64_t>(mine));
    }
#endif
    return static_cast<int>(std::max(1U, std::thread::hardware_concurrency()));
}

// Kodowanie animacji odcinkami po `kPart` klatek w kilku wątkach (7-17). Odcinki rozpoczynają się po kolei, a
// klatki przychodzą po kolei, więc najstarszy niegotowy odcinek zawsze ma wątek i limit pamięci nie
// zakleszcza.
class ParallelEncoder {
public:
    ParallelEncoder(int src_w, int src_h, int w, int h) : w_(w), h_(h) {
        const std::size_t src = static_cast<std::size_t>(src_w) * src_h * 4;
        const std::size_t dst = static_cast<std::size_t>(w) * h * 4;
        const std::size_t fit = kThreadMemory / ((src * 2) + (dst * 6));  // kopia klatki, płótna kodera
        const int threads = std::clamp(static_cast<int>(std::min<std::size_t>(fit, 64)), 1, core_count());
        try {
            for (int i = 0; i < threads; ++i) {
                threads_.emplace_back([this] { work(); });
            }
        } catch (...) {
            stop();  // bez tego już uruchomione wątki czekałyby bez końca
            throw;
        }
    }
    ParallelEncoder(const ParallelEncoder&) = delete;
    ParallelEncoder& operator=(const ParallelEncoder&) = delete;
    ParallelEncoder(ParallelEncoder&&) = delete;
    ParallelEncoder& operator=(ParallelEncoder&&) = delete;
    ~ParallelEncoder() { stop(); }

    void add(const Image& canvas, int ms) {
        std::unique_lock lock(mutex_);
        room_.wait(lock, [&] { return error_ || waiting_ == 0 || waiting_ + canvas.rgba.size() <= kQueue; });
        if (error_) {
            std::rethrow_exception(error_);
        }
        if (parts_.empty() || parts_.back()->added == kPart) {
            if (!parts_.empty()) {
                parts_.back()->closed = true;
            }
            parts_.push_back(std::make_unique<Part>());
        }
        Part& part = *parts_.back();
        part.frames.push_back(Frame{canvas, ms});
        ++part.added;
        waiting_ += canvas.rgba.size();
        ready_.notify_all();
    }

    // Kończy wątki i składa odcinki w jeden plik.
    std::vector<std::uint8_t> finish(int plays) {
        {
            const std::scoped_lock lock(mutex_);
            if (!parts_.empty()) {
                parts_.back()->closed = true;
            }
            finished_ = true;
        }
        ready_.notify_all();
        threads_.clear();  // jthread: czeka na koniec
        if (error_) {
            std::rethrow_exception(error_);
        }
        const MuxPtr mux(WebPMuxNew(), WebPMuxDelete);
        const WebPMuxAnimParams params{0, plays};
        if (!mux || WebPMuxSetCanvasSize(mux.get(), w_, h_) != WEBP_MUX_OK ||
            WebPMuxSetAnimationParams(mux.get(), &params) != WEBP_MUX_OK) {
            fail("internal");
        }
        for (const auto& part : parts_) {
            append(mux.get(), *part);
        }
        OwnedData done;
        if (WebPMuxAssemble(mux.get(), &done.data) != WEBP_MUX_OK) {
            fail("internal");
        }
        return {done.data.bytes, done.data.bytes + done.data.size};  // NOLINT(*-pointer-arithmetic)
    }

private:
    static constexpr int kPart = 12;
    static constexpr std::size_t kQueue = std::size_t{192} << 20U;         // klatki czekające na wątek
    static constexpr std::size_t kThreadMemory = std::size_t{384} << 20U;  // razem na wątki

    struct Frame {
        Image image;
        int ms = 0;
    };
    struct Part {
        std::deque<Frame> frames;
        int added = 0;
        bool closed = false;
        // Wynik wątku:
        int total_ms = 0;
        OwnedData webp;
        std::vector<std::uint8_t> first;  // pełna pierwsza klatka, gdy koder ją przyciął
    };

    void stop() {
        {
            const std::scoped_lock lock(mutex_);
            finished_ = true;
            if (!error_) {
                error_ = std::make_exception_ptr(Failure{"internal"});
            }
        }
        ready_.notify_all();
        threads_.clear();
    }

    void work() {
        try {
            for (;;) {
                Part* part = nullptr;
                {
                    std::unique_lock lock(mutex_);
                    ready_.wait(lock, [&] { return error_ || next_ < parts_.size() || finished_; });
                    if (error_ || next_ >= parts_.size()) {
                        return;
                    }
                    part = parts_[next_++].get();
                }
                encode_part(*part);
            }
        } catch (...) {
            {
                const std::scoped_lock lock(mutex_);
                if (!error_) {
                    error_ = std::current_exception();
                }
            }
            ready_.notify_all();
            room_.notify_all();
        }
    }

    std::optional<Frame> take(Part& part) {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return error_ || !part.frames.empty() || part.closed; });
        if (error_ || part.frames.empty()) {
            return std::nullopt;
        }
        Frame f = std::move(part.frames.front());
        part.frames.pop_front();
        waiting_ -= f.image.rgba.size();
        room_.notify_all();
        return f;
    }

    void encode_part(Part& part) {
        WebPConfig config;
        WebPAnimEncoderOptions opt;
        if (WebPConfigInit(&config) == 0 || WebPAnimEncoderOptionsInit(&opt) == 0) {
            fail("internal");
        }
        config.quality = kAnimQuality;
        config.method = 2;  // setki klatek: szybkość ważniejsza od kilku procent rozmiaru
        const EncoderPtr enc(WebPAnimEncoderNew(w_, h_, &opt), WebPAnimEncoderDelete);
        WebPPicture first;
        if (!enc || WebPPictureInit(&first) == 0) {
            fail("internal");
        }
        const PicturePtr first_guard(&first, WebPPictureFree);
        bool started = false;
        while (auto f = take(part)) {
            WebPPicture pic;
            if (WebPPictureInit(&pic) == 0) {
                fail("internal");
            }
            const PicturePtr guard(&pic, WebPPictureFree);
            pic.use_argb = 1;
            pic.width = f->image.w;
            pic.height = f->image.h;
            if (WebPPictureImportRGBA(&pic, f->image.rgba.data(), f->image.w * 4) == 0 ||
                ((w_ != pic.width || h_ != pic.height) && WebPPictureRescale(&pic, w_, h_) == 0) ||
                (!started && WebPPictureCopy(&pic, &first) == 0) ||
                WebPAnimEncoderAdd(enc.get(), &pic, part.total_ms, &config) == 0) {
                fail("internal");
            }
            started = true;
            part.total_ms += f->ms;
        }
        {
            const std::scoped_lock lock(mutex_);
            if (error_) {
                return;
            }
        }
        if (WebPAnimEncoderAdd(enc.get(), nullptr, part.total_ms, nullptr) == 0 ||
            WebPAnimEncoderAssemble(enc.get(), &part.webp.data) == 0) {
            fail("internal");
        }
        // Koder wycina z pierwszej klatki przezroczyste brzegi. Na początku pliku to nie przeszkadza, w
        // środku zostałby tam obraz z poprzedniego odcinka, więc taka klatka jest kodowana w całości.
        const MuxPtr mux(WebPMuxCreate(&part.webp.data, 0), WebPMuxDelete);
        WebPMuxFrameInfo info{};
        if (!mux || WebPMuxGetFrame(mux.get(), 1, &info) != WEBP_MUX_OK) {
            fail("internal");
        }
        int fw = 0;
        int fh = 0;
        const bool known = WebPGetInfo(info.bitstream.bytes, info.bitstream.size, &fw, &fh) != 0;
        WebPDataClear(&info.bitstream);
        if (!known) {
            fail("internal");
        }
        if (fw != w_ || fh != h_) {
            part.first = encode_picture(first, config);
        }
    }

    void append(WebPMux* out, const Part& part) const {
        const MuxPtr in(WebPMuxCreate(&part.webp.data, 0), WebPMuxDelete);
        int frames = 0;
        if (!in || WebPMuxNumChunks(in.get(), WEBP_CHUNK_ANMF, &frames) != WEBP_MUX_OK) {
            fail("internal");
        }
        const bool single =
            frames == 0;  // odcinek z jedną klatką koder zapisuje jako zwykły obraz, bez czasu
        for (int i = 1; i <= std::max(frames, 1); ++i) {
            WebPMuxFrameInfo info{};
            if (WebPMuxGetFrame(in.get(), static_cast<std::uint32_t>(i), &info) != WEBP_MUX_OK) {
                fail("internal");
            }
            const OwnedBitstream owned{&info.bitstream};
            WebPMuxFrameInfo put = info;
            put.id = WEBP_CHUNK_ANMF;
            if (single) {
                put.duration = part.total_ms;
            }
            if (i == 1) {
                put.blend_method = WEBP_MUX_NO_BLEND;
                if (!part.first.empty()) {
                    put.bitstream = WebPData{part.first.data(), part.first.size()};
                    put.x_offset = 0;
                    put.y_offset = 0;
                }
            }
            if (WebPMuxPushFrame(out, &put, 1) != WEBP_MUX_OK) {
                fail("internal");
            }
        }
    }

    struct OwnedBitstream {
        WebPData* data;
        explicit OwnedBitstream(WebPData* d) : data(d) {}
        OwnedBitstream(const OwnedBitstream&) = delete;
        OwnedBitstream& operator=(const OwnedBitstream&) = delete;
        OwnedBitstream(OwnedBitstream&&) = delete;
        OwnedBitstream& operator=(OwnedBitstream&&) = delete;
        ~OwnedBitstream() { WebPDataClear(data); }
    };

    int w_;
    int h_;
    std::mutex mutex_;
    std::condition_variable ready_;  // nowa klatka, nowy odcinek albo koniec
    std::condition_variable room_;   // zwolniło się miejsce w kolejce
    std::vector<std::unique_ptr<Part>> parts_;
    std::size_t next_ = 0;
    std::size_t waiting_ = 0;
    bool finished_ = false;
    std::exception_ptr error_;
    std::vector<std::jthread> threads_;  // ostatnie: niszczone jako pierwsze
};

// Animacja → jeden animowany WebP `orig`: te same czasy klatek, pętla, proporcje i przezroczystość.
Variant encode_animation(const std::vector<std::uint8_t>& in, int orig_max) {
    std::optional<ParallelEncoder> enc;
    Variant out{"orig", 0, 0, {}};
    int frames = 0;
    std::int64_t at_ms = 0;
    std::uint64_t pixels = 0;
    const FrameSink sink = [&](const Image& canvas, int ms) {
        pixels += static_cast<std::uint64_t>(canvas.w) * static_cast<std::uint64_t>(canvas.h);
        if (frames >= kMaxFrames || pixels > kMaxAnimPixels) {
            fail("too_large");
        }
        if (!enc) {
            std::tie(out.w, out.h) = target_size(canvas, "orig", orig_max).value();
            enc.emplace(canvas.w, canvas.h, out.w, out.h);
        }
        // Klatka do 10 ms to w praktyce „bez podanego czasu”: przeglądarki pokazują ją 100 ms.
        const int shown = ms <= 10 ? 100 : ms;
        at_ms += shown;
        if (at_ms > 3'600'000) {
            fail("too_large");
        }
        enc->add(canvas, shown);
        ++frames;
    };
    int plays = 0;
    try {
        if (has_sig(in, "\x89PNG\r\n\x1a\n")) {
            plays = decode_apng(in, sink);
        } else if (has_sig(in, "GIF8")) {
            plays = decode_gif(in, sink);
        } else if (has_sig(in, "RIFF") && has_sig(in, "WEBP", 8)) {
            plays = decode_webp_animation(in, sink);
        } else {
            fail(has_sig(in, "\xFF\xD8\xFF") ? "static" : "invalid");
        }
    } catch (const Failure& f) {
        // Plik urwany, uszkodzony dalej albo ponad limit (7-29): gra początek, który dało się odczytać.
        const std::string_view code(f.code);
        if (frames < 2 || (code != "invalid" && code != "too_large")) {
            throw;
        }
    }
    if (!enc || frames < 2) {
        fail("static");
    }
    out.webp = enc->finish(plays);
    return out;
}

// Argumenty są ASCII (liczby, nazwy wariantów, adres); znak spoza ASCII staje się '?', więc nie przejdzie
// walidacji.
std::string narrow(const std::wstring& w) {
    std::string out;
    out.reserve(w.size());
    for (const wchar_t c : w) {
        out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
    }
    return out;
}

bool valid_variant(std::string_view v) {
    static constexpr std::string_view kWidths[] = {"w256", "w512", "w1024", "w1920", "w3840"};
    return std::ranges::find(kWidths, v) != std::end(kWidths);
}

#ifdef _WIN32
void set_binary_stdio() {
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
}

// Testy izolacji: w AppContainer bez uprawnień połączenie i odczyt pliku muszą się nie udać.
int probe_network(const std::string& host_port) {
    WSADATA wsa;
    (void)WSAStartup(MAKEWORD(2, 2), &wsa);
    const auto colon = host_port.rfind(':');
    addrinfo* res = nullptr;
    const bool resolved =
        colon != std::string::npos && getaddrinfo(host_port.substr(0, colon).c_str(),
                                                  host_port.substr(colon + 1).c_str(), nullptr, &res) == 0;
    bool connected = false;
    if (resolved) {
        // Nieblokujące połączenie z limitem 2 s: w AppContainer pakiety są gubione po cichu, więc zwykłe
        // `connect` czekałoby na limit TCP.
        const SOCKET s = socket(res->ai_family, SOCK_STREAM, IPPROTO_TCP);
        if (s != INVALID_SOCKET) {
            u_long nonblocking = 1;
            (void)ioctlsocket(s, FIONBIO, &nonblocking);
            if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0) {
                connected = true;
            }
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(s, &writable);
            timeval wait{2, 0};
            if (!connected && select(0, nullptr, &writable, nullptr, &wait) == 1) {
                int err = 0;
                int len = sizeof err;
                connected = getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) ==
                                0 &&  // NOLINT
                            err == 0;
            }
            closesocket(s);
        }
        freeaddrinfo(res);
    }
    std::cout << (connected ? R"({"probe":"allowed"})" : R"({"probe":"denied"})") << '\n';
    return 0;
}

int probe_file(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool opened = h != INVALID_HANDLE_VALUE;
    if (opened) {
        CloseHandle(h);
    }
    std::cout << (opened ? R"({"probe":"allowed"})" : R"({"probe":"denied"})") << '\n';
    return 0;
}
#endif

int run(const std::vector<std::wstring>& args) {
    int orig_max = 2000;
    bool animated = false;
    std::vector<std::string> names{"orig"};
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == L"--version") {
            std::cout << "es-imgdec " << es::common::kVersion << '\n';
            return 0;
        }
#ifdef _WIN32
        if (a == L"--probe-network" && has_value) {
            return probe_network(narrow(args[i + 1]));
        }
        if (a == L"--probe-file" && has_value) {
            return probe_file(args[i + 1]);
        }
        if (a == L"--probe-cores") {
            DWORD_PTR mine = 0;
            DWORD_PTR all = 0;
            (void)GetProcessAffinityMask(GetCurrentProcess(), &mine, &all);
            std::cout << mine << '\n';
            return 0;
        }
        if (a == L"--probe-hang") {
            Sleep(INFINITE);
        }
#endif
        if (a == L"--animated") {
            animated = true;
        } else if (a == L"--orig-max" && has_value) {
            orig_max = static_cast<int>(
                std::clamp(std::wcstol(args[++i].c_str(), nullptr, 10), 16L, static_cast<long>(kMaxSide)));
        } else if (a == L"--variants" && has_value) {
            std::string list = narrow(args[i + 1]);
            ++i;
            std::size_t start = 0;
            while (start <= list.size()) {
                const std::size_t comma = list.find(',', start);
                std::string v =
                    list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                if (!valid_variant(v)) {
                    std::cout << R"({"error":"usage"})" << '\n';
                    return 2;
                }
                names.push_back(std::move(v));
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
        } else {
            std::cout << R"({"error":"usage"})" << '\n';
            return 2;
        }
    }

    std::vector<std::uint8_t> input;
    input.reserve(1U << 20U);
    char buf[65536];
    for (;;) {
        const std::size_t n = std::fread(buf, 1, sizeof buf, stdin);
        if (n == 0) {
            break;
        }
        if (input.size() + n > (animated ? kMaxAnimInput : kMaxInput)) {
            std::cout << R"({"error":"too_large"})" << '\n';
            return 2;
        }
        input.insert(input.end(), buf, buf + n);  // NOLINT(*-pointer-arithmetic)
    }
    try {
        Image img;  // przy animacji tylko wymiary
        std::vector<Variant> out;
        if (animated) {
            out.push_back(encode_animation(input, orig_max));
            img.w = out.front().w;
            img.h = out.front().h;
            names.clear();
        } else {
            img = decode(input);
        }
        for (const std::string& name : names) {
            if (const auto size = target_size(img, name, orig_max)) {
                out.push_back(
                    Variant{name, size->first, size->second, encode(img, size->first, size->second)});
            }
        }
        std::string head =
            R"({"w":)" + std::to_string(img.w) + R"(,"h":)" + std::to_string(img.h) + R"(,"variants":[)";
        for (std::size_t i = 0; i < out.size(); ++i) {
            head += (i == 0 ? "" : ",") + std::string(R"({"name":")") + out[i].name + R"(","w":)" +
                    std::to_string(out[i].w) + R"(,"h":)" + std::to_string(out[i].h) + R"(,"bytes":)" +
                    std::to_string(out[i].webp.size()) + "}";
        }
        head += "]}\n";
        bool written = std::fwrite(head.data(), 1, head.size(), stdout) == head.size();
        for (const Variant& v : out) {
            written = written && std::fwrite(v.webp.data(), 1, v.webp.size(), stdout) == v.webp.size();
        }
        return written && std::fflush(stdout) == 0 ? 0 : 2;
    } catch (const Failure& f) {
        std::cout << R"({"error":")" << f.code << R"("})" << '\n';
        return 2;
    } catch (const std::exception&) {
        std::cout << R"({"error":"internal"})" << '\n';
        return 2;
    }
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    set_binary_stdio();
    return run(std::vector<std::wstring>(argv + 1, argv + argc));  // NOLINT(*-pointer-arithmetic)
}
#elif defined(__ANDROID__)
// Biblioteka usługi `DecodeService` (proces izolowany): potoki zamiast stdin i stdout, dalej ten sam program.
extern "C" JNIEXPORT void JNICALL Java_io_github_c4rl0s79_emustartnew_DecodeService_decode(
    JNIEnv* env, jclass /*self*/, jint input, jint output, jobjectArray list) {
    std::vector<std::wstring> args;
    for (jsize i = 0; i < env->GetArrayLength(list); ++i) {
        auto* const text = static_cast<jstring>(env->GetObjectArrayElement(list, i));
        const char* const utf = env->GetStringUTFChars(text, nullptr);
        if (utf == nullptr) {
            return;
        }
        const std::string_view a(utf);
        args.emplace_back(a.begin(), a.end());
        env->ReleaseStringUTFChars(text, utf);
    }
    if (dup2(input, STDIN_FILENO) < 0 || dup2(output, STDOUT_FILENO) < 0) {
        return;
    }
    close(input);
    close(output);
    const char ready = '\x06';  // `es::imgdec::kReady`
    if (write(STDOUT_FILENO, &ready, 1) != 1) {
        return;
    }
    (void)run(args);
    std::cout.flush();
    (void)std::fflush(stdout);
    close(STDOUT_FILENO);
}
#else
int main(int argc, char** argv) {
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) {
        const std::string a(argv[i]);  // NOLINT(*-pointer-arithmetic)
        args.emplace_back(a.begin(), a.end());
    }
    return run(args);
}
#endif
