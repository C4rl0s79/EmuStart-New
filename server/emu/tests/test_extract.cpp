#include "es/srv/emu/archive_extractor.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace es::srv::emu;
namespace fs = std::filesystem;

namespace {

struct ZipItem {
    std::string name;
    std::string data;
    std::uint32_t ext_attr = 0;  // 0120777 << 16 dla symlinku Unix
};

std::uint32_t crc32_of(std::string_view s) {
    std::uint32_t c = 0xFFFFFFFFU;
    for (const unsigned char b : s) {
        c ^= b;
        for (int i = 0; i < 8; ++i) {
            c = (c & 1U) != 0U ? (c >> 1U) ^ 0xEDB88320U : (c >> 1U);
        }
    }
    return ~c;
}

void put16(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFU));
    out.push_back(static_cast<char>((v >> 8U) & 0xFFU));
}

void put32(std::string& out, std::uint32_t v) {
    put16(out, static_cast<std::uint16_t>(v & 0xFFFFU));
    put16(out, static_cast<std::uint16_t>((v >> 16U) & 0xFFFFU));
}

void write_zip(const fs::path& path, const std::vector<ZipItem>& items) {
    std::string buf;
    std::string central;
    for (const ZipItem& it : items) {
        const auto offset = static_cast<std::uint32_t>(buf.size());
        const std::uint32_t crc = crc32_of(it.data);
        const auto sz = static_cast<std::uint32_t>(it.data.size());
        const auto nlen = static_cast<std::uint16_t>(it.name.size());
        // Local file header
        put32(buf, 0x04034B50U);
        put16(buf, 20);
        put16(buf, 0);
        put16(buf, 0);  // stored
        put16(buf, 0);
        put16(buf, 0);
        put32(buf, crc);
        put32(buf, sz);
        put32(buf, sz);
        put16(buf, nlen);
        put16(buf, 0);
        buf.append(it.name);
        buf.append(it.data);
        // Central directory header
        put32(central, 0x02014B50U);
        put16(central, static_cast<std::uint16_t>((3U << 8U) | 20U));  // Unix
        put16(central, 20);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, crc);
        put32(central, sz);
        put32(central, sz);
        put16(central, nlen);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, it.ext_attr);
        put32(central, offset);
        central.append(it.name);
    }
    const auto cd_offset = static_cast<std::uint32_t>(buf.size());
    const auto cd_size = static_cast<std::uint32_t>(central.size());
    buf.append(central);
    // End of central directory
    put32(buf, 0x06054B50U);
    put16(buf, 0);
    put16(buf, 0);
    put16(buf, static_cast<std::uint16_t>(items.size()));
    put16(buf, static_cast<std::uint16_t>(items.size()));
    put32(buf, cd_size);
    put32(buf, cd_offset);
    put16(buf, 0);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << buf;
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("es-extract-test-" + std::to_string(GetCurrentProcessId()));
    TempDir() {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("6b-2: es-extract listuje i rozpakowuje poprawny ZIP", "[fast][server][emu]") {
    TempDir tmp;
    const fs::path zip = tmp.path / "ok.zip";
    write_zip(zip, {{"sub/hello.txt", "czesc"}, {"root.bin", "123456"}});

    ArchiveExtractor ex(fs::path(ES_EXTRACT_EXE));
    const auto listed = ex.list(zip);
    REQUIRE(listed.has_value());
    REQUIRE(listed->size() == 2);
    CHECK((*listed)[0].path == "sub/hello.txt");
    CHECK((*listed)[0].size == 5);

    const fs::path out = tmp.path / "out";
    const auto stats = ex.extract(zip, out);
    REQUIRE(stats.has_value());
    CHECK(stats->files == 2);
    CHECK(stats->bytes == 11);
    CHECK(fs::exists(out / "sub" / "hello.txt"));
    CHECK(fs::exists(out / "root.bin"));
}

TEST_CASE("6b-2 T-27: es-extract odrzuca path traversal, symlinki i przekroczenie limitow",
          "[fast][server][emu]") {
    TempDir tmp;
    ArchiveExtractor ex(fs::path(ES_EXTRACT_EXE));

    // Path traversal
    const fs::path evil = tmp.path / "traversal.zip";
    write_zip(evil, {{"../uciekam.txt", "x"}});
    CHECK_FALSE(ex.extract(evil, tmp.path / "dest1").has_value());
    CHECK_FALSE(fs::exists(tmp.path / "uciekam.txt"));

    // Symlink
    const fs::path sym = tmp.path / "symlink.zip";
    write_zip(sym, {{"link.txt", "target.txt", 0120777U << 16U}});
    CHECK_FALSE(ex.extract(sym, tmp.path / "dest2").has_value());

    // Limit rozmiaru i liczby plików
    const fs::path big = tmp.path / "limits.zip";
    write_zip(big, {{"a.txt", "1234567890"}, {"b.txt", "1234567890"}});
    ExtractLimits lim_bytes;
    lim_bytes.max_bytes = 5;
    CHECK_FALSE(ex.extract(big, tmp.path / "dest3", lim_bytes).has_value());

    ExtractLimits lim_files;
    lim_files.max_files = 1;
    CHECK_FALSE(ex.extract(big, tmp.path / "dest4", lim_files).has_value());

    // Review #2: nazwy urządzeń Windows i końcowe kropki/spacje.
    const fs::path dev = tmp.path / "device.zip";
    write_zip(dev, {{"sub/CON.txt", "x"}});
    CHECK_FALSE(ex.extract(dev, tmp.path / "dest5").has_value());

    const fs::path trail = tmp.path / "trail.zip";
    write_zip(trail, {{"bad.", "x"}});
    CHECK_FALSE(ex.extract(trail, tmp.path / "dest6").has_value());
}

TEST_CASE("6b-review #1: es-extract list nie zakleszcza sie przy duzym wyjsciu >4 KiB",
          "[fast][server][emu]") {
    TempDir tmp;
    std::vector<ZipItem> items;
    items.reserve(200);
    for (int i = 0; i < 200; ++i) {
        items.push_back({"dir/subdir/file_with_long_name_" + std::to_string(i) + ".bin", "x"});
    }
    const fs::path big_list = tmp.path / "many.zip";
    write_zip(big_list, items);

    ArchiveExtractor ex(fs::path(ES_EXTRACT_EXE));
    const auto listed = ex.list(big_list, std::chrono::milliseconds{10'000});
    REQUIRE(listed.has_value());
    CHECK(listed->size() == 200);
}

TEST_CASE("es-extract: odrzuca nazwy urzadzen Windows, podwojne ukośniki i znaki sterujace",
          "[fast][server][emu]") {
    TempDir tmp;
    ArchiveExtractor ex(fs::path(ES_EXTRACT_EXE));
    for (const char* bad : {"CON .txt", "dir//file.txt", "COM0", "bad\x7f.txt"}) {
        const fs::path zp = tmp.path / "bad_name.zip";
        write_zip(zp, {{bad, "payload", 0}});
        const auto listed = ex.list(zp, std::chrono::milliseconds{5'000});
        INFO(bad);
        CHECK_FALSE(listed.has_value());
    }
}
