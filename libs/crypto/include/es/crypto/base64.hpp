#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace es::crypto {

// base64url (RFC 4648 §5) bez dopełnienia `=`. 32 bajty dają 43 znaki.
[[nodiscard]] std::string base64url_encode(std::span<const std::uint8_t> data);

}  // namespace es::crypto
