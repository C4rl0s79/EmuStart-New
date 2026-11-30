#pragma once

#include "es/common/result.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::crypto {

// Małe litery, bez separatorów.
[[nodiscard]] std::string to_hex(std::span<const std::uint8_t> data);

// Akceptuje małe i wielkie litery; błąd `invalid_argument` dla nieparzystej długości lub znaku spoza
// [0-9a-fA-F].
[[nodiscard]] es::common::Result<std::vector<std::uint8_t>> from_hex(std::string_view hex);

}  // namespace es::crypto
