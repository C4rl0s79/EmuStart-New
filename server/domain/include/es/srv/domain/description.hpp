#pragma once

// Opisy gier (ADR 0012, THREAT-MODEL T-63, R3-16). Sanityzator czyta HTML tokenizerem (nie wyrażeniami
// regularnymi) i buduje strukturę bloków: akapit, nagłówek, element listy; w spanach tylko pogrubienie i
// kursywa. Wynik nie zawiera znaczników, atrybutów ani adresów: linki i obrazy znikają, zostaje ich tekst.
// Zawartość elementów wykonywalnych i niewidocznych (`script`, `style`, `template`, `svg`, `math`...) jest
// usuwana w całości. Limity kontraktu (span ≤ 4096 znaków, ≤ 64 spany w bloku, ≤ 512 bloków) są spełniane
// podziałem, a nadmiar bloków jest obcinany: sanityzator nigdy nie zwraca błędu.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::domain {

// Dalsza część wejścia jest pomijana.
inline constexpr std::size_t kMaxDescriptionInput = std::size_t{1} << 20U;

[[nodiscard]] std::vector<api::DescriptionBlock> sanitize_description(std::string_view html);

// Klucz opisu GOG `product_description_N` / `product_feature_N` (ADR 0012): zaślepka zamiast tekstu albo
// odwołanie do opisu produktu N. Rozwiązanie (API GOG): `es_srv_gog`.
struct DescriptionRef {
    bool feature = false;    // false = description
    std::string product_id;  // same cyfry; poprawne odwołanie ma 6–12

    friend bool operator==(const DescriptionRef&, const DescriptionRef&) = default;
};
struct DescriptionKey {
    std::size_t pos = 0;
    std::size_t len = 0;
    DescriptionRef ref;
};
// Wszystkie klucze w tekście (co najmniej jedna cyfra po prefiksie), w kolejności wystąpienia.
[[nodiscard]] std::vector<DescriptionKey> find_keys(std::string_view text);
// Całe pole albo cały blok opisu jest kluczem z 6–12 cyframi.
[[nodiscard]] std::optional<DescriptionRef> find_reference(std::string_view text);
[[nodiscard]] std::optional<DescriptionRef> find_reference(const std::vector<api::DescriptionBlock>& blocks);

// Kolejność automatycznego wyboru źródła: ręczny > GOG > Steam > LaunchBox > IGDB > plik lokalny (mniejsze =
// lepsze).
[[nodiscard]] int source_rank(api::DescriptionSource source) noexcept;

}  // namespace es::srv::domain
