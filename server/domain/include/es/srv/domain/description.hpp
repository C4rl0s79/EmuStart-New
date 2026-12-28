#pragma once

// Opisy gier po stronie serwera (ADR 0012): klucze GOG i kolejność źródeł. Czyszczenie HTML:
// `es/api/description_html.hpp`.

#include "es/api/description_html.hpp"
#include "es/api/dto.hpp"
#include "es/api/enums.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::domain {

using api::kMaxDescriptionInput;
using api::sanitize_description;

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

// Zwykły tekst → HTML dla `sanitize_description`: każda linia osobno (listy cech bez znaczników).
[[nodiscard]] std::string text_as_html(std::string_view text);

// Kolejność automatycznego wyboru źródła: ręczny > GOG > Steam > LaunchBox > IGDB > plik lokalny (mniejsze =
// lepsze).
[[nodiscard]] int source_rank(api::DescriptionSource source) noexcept;

}  // namespace es::srv::domain
