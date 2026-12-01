// es-imgdec: dekodowanie grafik z internetu w osobnym, izolowanym procesie (ADR 0020, THREAT-MODEL T-65,
// T-66). Wejście: bajty obrazu na stdin. Wyjście na stdout: wiersz JSON z wymiarami i listą wariantów, potem
// bajty wariantów (zawsze ponownie kodowany WebP). Błąd: wiersz {"error":"..."} i kod wyjścia 2. Proces nie
// otwiera plików ani sieci; uruchamia go `ImageDecoder` w AppContainer bez uprawnień, z Job Object i limitem
// czasu.
#include "es/common/version.hpp"

#include <png.h>
#include <turbojpeg.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

struct Failure {
    const char* code;  // invalid | too_large | unsupported | internal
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
            fail("unsupported");  // shortcut: animacje odrzucane do etapu 7 (animowane okładki)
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
        fail("unsupported");  // shortcut: animacje odrzucane do etapu 7 (animowane okładki)
    }
    Image out{f.width, f.height,
              std::vector<std::uint8_t>(static_cast<std::size_t>(f.width) *
                                        static_cast<std::size_t>(f.height) * 4)};
    if (WebPDecodeRGBAInto(in.data(), in.size(), out.rgba.data(), out.rgba.size(), f.width * 4) == nullptr) {
        fail("invalid");
    }
    return out;
}

Image decode(const std::vector<std::uint8_t>& in) {
    const auto starts = [&in](std::string_view sig, std::size_t at = 0) {
        return in.size() >= at + sig.size() &&
               std::string_view(reinterpret_cast<const char*>(in.data()) + at, sig.size()) == sig;  // NOLINT
    };
    if (starts("\x89PNG\r\n\x1a\n")) {
        return decode_png(in);
    }
    if (starts("\xFF\xD8\xFF")) {
        return decode_jpeg(in);
    }
    if (starts("RIFF") && starts("WEBP", 8)) {
        return decode_webp(in);
    }
    if (starts("GIF8")) {
        fail("unsupported");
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
        if (a == L"--probe-hang") {
            Sleep(INFINITE);
        }
#endif
        if (a == L"--orig-max" && has_value) {
            orig_max = std::clamp(_wtoi(args[++i].c_str()), 16, kMaxSide);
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
        if (input.size() + n > kMaxInput) {
            std::cout << R"({"error":"too_large"})" << '\n';
            return 2;
        }
        input.insert(input.end(), buf, buf + n);  // NOLINT(*-pointer-arithmetic)
    }
    try {
        const Image img = decode(input);
        std::vector<Variant> out;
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
