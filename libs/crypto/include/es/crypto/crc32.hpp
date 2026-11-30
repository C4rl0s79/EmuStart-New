#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace es::crypto {

// CRC-32 (IEEE 802.3, wielomian odbity 0xEDB88320, jak w zlib/PNG/ZIP), liczony strumieniowo.
// Służy tylko do zgodności z DAT i archiwami; nie jest skrótem kryptograficznym.
class Crc32 {
public:
    Crc32& update(std::span<const std::uint8_t> data) noexcept;
    Crc32& update(std::string_view data) noexcept;
    [[nodiscard]] std::uint32_t value() const noexcept { return ~state_; }
    void reset() noexcept { state_ = 0xFFFFFFFFu; }

private:
    std::uint32_t state_ = 0xFFFFFFFFu;
};

[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> data) noexcept;
[[nodiscard]] std::uint32_t crc32(std::string_view data) noexcept;

}  // namespace es::crypto
