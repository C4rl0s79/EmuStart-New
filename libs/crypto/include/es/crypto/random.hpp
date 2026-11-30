#pragma once

#include "es/common/result.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace es::crypto {

inline constexpr std::size_t kDefaultTokenBytes = 32;  // 256 bit
inline constexpr std::size_t kMaxTokenBytes = 1024;

// Bajty z CSPRNG systemu (OpenSSL RAND_bytes). Błąd `random_failure`, gdy generator nie jest gotowy.
[[nodiscard]] es::common::Result<void> random_fill(std::span<std::uint8_t> out);
[[nodiscard]] es::common::Result<std::vector<std::uint8_t>> random_bytes(std::size_t n);

// Losowy token: `nbytes` bajtów z CSPRNG zapisanych jako base64url bez dopełnienia (32 bajty = 43 znaki).
// `nbytes` musi mieścić się w [16, 1024] (128 bit do 8 Kibit); poza zakresem `invalid_argument`.
[[nodiscard]] es::common::Result<std::string> random_token(std::size_t nbytes = kDefaultTokenBytes);

}  // namespace es::crypto
