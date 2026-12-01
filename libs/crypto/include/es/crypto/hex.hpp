#pragma once

#include "es/common/result.hpp"
#include "es/crypto/hash.hpp"

#include <cstdint>
#include <optional>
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

// SHA-256 w postaci kanonicznej API (`Sha256`: dokładnie 64 znaki [0-9a-f]); nullopt dla każdej innej.
[[nodiscard]] std::optional<Sha256Digest> sha256_from_hex(std::string_view hex) noexcept;

}  // namespace es::crypto
