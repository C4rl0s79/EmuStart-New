#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::crypto {

// base64url (RFC 4648 §5) bez dopełnienia `=`. 32 bajty dają 43 znaki.
[[nodiscard]] std::string base64url_encode(std::span<const std::uint8_t> data);
// Obcy znak (także `=`) albo niemożliwa długość → nullopt.
[[nodiscard]] std::optional<std::string> base64url_decode(std::string_view text);

}  // namespace es::crypto
