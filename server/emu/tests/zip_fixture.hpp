#pragma once
// Minimalny ZIP (bez kompresji) do testów ekstraktora i pakietów.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu::test {

struct ZipItem {
    std::string name;
    std::string data;
    std::uint32_t ext_attr = 0;  // 0120777 << 16 dla symlinku Unix
};

inline std::uint32_t crc32_of(std::string_view s) {
    std::uint32_t c = 0xFFFFFFFFU;
    for (const unsigned char b : s) {
        c ^= b;
        for (int i = 0; i < 8; ++i) {
            c = (c & 1U) != 0U ? (c >> 1U) ^ 0xEDB88320U : (c >> 1U);
        }
    }
    return ~c;
}

inline void put16(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFU));
    out.push_back(static_cast<char>((v >> 8U) & 0xFFU));
}

inline void put32(std::string& out, std::uint32_t v) {
    put16(out, static_cast<std::uint16_t>(v & 0xFFFFU));
    put16(out, static_cast<std::uint16_t>((v >> 16U) & 0xFFFFU));
}

inline void write_zip(const std::filesystem::path& path, const std::vector<ZipItem>& items) {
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

}  // namespace es::srv::emu::test
