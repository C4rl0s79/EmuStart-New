#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace es::common {

// Znaki niezastrzeżone RFC 3986 §2.3.
[[nodiscard]] bool url_unreserved(char c) noexcept;
// application/x-www-form-urlencoded i parametry adresu: wszystko poza znakami niezastrzeżonymi jako %XX.
[[nodiscard]] std::string url_encode(std::string_view s);
// `+` to spacja; niepoprawne %XX → nullopt.
[[nodiscard]] std::optional<std::string> url_decode(std::string_view s);
// Zdekodowana wartość parametru zapytania (bez `?`). Brak, powtórzenie albo złe kodowanie → nullopt.
[[nodiscard]] std::optional<std::string> query_param(std::string_view query, std::string_view name);

}  // namespace es::common
