#pragma once

#include "es/common/result.hpp"

#include <string>
#include <string_view>

namespace es::common {

// Ścisłe UTF-8: odrzuca zapis nadmiarowy (overlong), surogaty, punkty > U+10FFFF i obcięte sekwencje.
[[nodiscard]] bool is_valid_utf8(std::string_view s) noexcept;

[[nodiscard]] Result<std::u32string> utf8_to_utf32(std::string_view s);
[[nodiscard]] Result<std::u16string> utf8_to_utf16(std::string_view s);
[[nodiscard]] Result<std::string> utf16_to_utf8(std::u16string_view s);

// `cps` powinno zawierać wartości skalarne Unicode (bez surogatów); inne są zastępowane przez U+FFFD.
[[nodiscard]] std::string utf32_to_utf8(std::u32string_view cps);

}  // namespace es::common
