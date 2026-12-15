#pragma once

// Kanoniczny JSON manifestów (docs/spec/es-manifest-v1.md §2):
//  - UTF-8 bez BOM, teksty w NFC, bez znaków U+0000-U+001F;
//  - klucze obiektów posortowane bajtowo, bez białych znaków, escape tylko `"` i `\`;
//  - liczby wyłącznie całkowite 0 <= n < 2^53; bez `null` (pole o wartości domyślnej się pomija);
//  - dokument jest poprawny tylko wtedy, gdy ponowny zapis daje identyczne bajty.

#include "es/manifest/errors.hpp"

#include <boost/json/value.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace es::manifest {

inline constexpr std::uint64_t kMaxSafeInteger = (std::uint64_t{1} << 53U) - 1U;
inline constexpr std::size_t kMaxDocumentBytes =
    std::size_t{256} * 1024U * 1024U;  // decyzja 2026-12-07 (R4-12)
inline constexpr std::size_t kMaxJsonDepth = 32;

// Zapis kanoniczny wartości. Wartość musi spełniać reguły (liczby całkowite w zakresie, bez null i bez
// ułamków); inaczej `non_canonical`.
[[nodiscard]] MResult<std::string> to_canonical(const boost::json::value& value);

// Ścisły odczyt: dokument > 256 MiB lub głębokość > 32 → `limit_exceeded`; każde odstępstwo od postaci
// kanonicznej (BOM, białe znaki, kolejność kluczy, duplikat klucza, escape inny niż `"` i `\`, `-0`, ułamek,
// liczba >= 2^53, `null`, tekst spoza NFC, znak sterujący) → `non_canonical`.
[[nodiscard]] MResult<boost::json::value> parse_canonical(std::string_view bytes);

// Tekst w NFC (Windows `IsNormalizedString`). Niepoprawne UTF-8 → false.
[[nodiscard]] bool is_nfc(std::string_view utf8);
// Tekst sprowadzony do NFC (Windows `NormalizeString`), np. nazwy plików GOG w NFD (5c-28). nullopt =
// niepoprawne UTF-8 albo błąd systemu.
[[nodiscard]] std::optional<std::string> to_nfc(std::string_view utf8);

}  // namespace es::manifest
