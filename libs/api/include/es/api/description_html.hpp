#pragma once

// Opisy gier z HTML, wspólne dla serwera i klienta (ADR 0012, THREAT-MODEL T-63, R3-16). Sanityzator czyta
// HTML tokenizerem (nie wyrażeniami regularnymi) i buduje strukturę bloków: akapit, nagłówek, element listy;
// w spanach tylko pogrubienie i kursywa. Wynik nie zawiera znaczników, atrybutów ani adresów: linki i obrazy
// znikają, zostaje ich tekst. Zawartość elementów wykonywalnych i niewidocznych (`script`, `style`,
// `template`, `svg`, `math`...) jest usuwana w całości. Limity kontraktu (span ≤ 4096 znaków, ≤ 64 spany w
// bloku, ≤ 512 bloków) są spełniane podziałem, a nadmiar bloków jest obcinany: sanityzator nigdy nie zwraca
// błędu.

#include "es/api/dto.hpp"

#include <cstddef>
#include <string_view>
#include <vector>

namespace es::api {

// Dalsza część wejścia jest pomijana.
inline constexpr std::size_t kMaxDescriptionInput = std::size_t{1} << 20U;

[[nodiscard]] std::vector<DescriptionBlock> sanitize_description(std::string_view html);

}  // namespace es::api
