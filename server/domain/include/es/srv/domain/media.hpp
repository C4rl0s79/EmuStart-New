#pragma once

// Warianty grafik (ADR 0020, „Rozdzielczości”): okładki, logo, ikony i hero tylko w `orig` (≤ 2000 px po
// dłuższym boku), tła i zrzuty dodatkowo w `w1920` i `w3840`. Wariant nigdy nie powiększa obrazu.

#include "es/api/enums.hpp"

#include <optional>
#include <vector>

namespace es::srv::domain {

inline constexpr int kOrigMaxSide = 2000;

struct ImageSize {
    int w = 0;
    int h = 0;
    friend bool operator==(const ImageSize&, const ImageSize&) = default;
};

[[nodiscard]] std::vector<api::MediaVariant> variants_for(api::MediaKind kind);

// Wymiary wariantu dla obrazu źródłowego; `nullopt` = wariant zbędny (np. `w3840` dla obrazu węższego niż
// 1920: byłby identyczny z mniejszym). Wymiary źródła muszą być dodatnie.
[[nodiscard]] std::optional<ImageSize> variant_size(api::MediaVariant variant, ImageSize source);

}  // namespace es::srv::domain
