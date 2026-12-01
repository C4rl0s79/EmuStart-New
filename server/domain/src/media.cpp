#include "es/srv/domain/media.hpp"

#include <algorithm>
#include <cstdint>

namespace es::srv::domain {

namespace {

// Skala z zaokrągleniem, co najmniej 1 piksel.
int scaled(int value, int num, int den) {
    const auto v = ((static_cast<std::int64_t>(value) * num) + (den / 2)) / den;
    return static_cast<int>(std::max<std::int64_t>(v, 1));
}

std::optional<int> width_of(api::MediaVariant v) {
    switch (v) {
        case api::MediaVariant::w256:
            return 256;
        case api::MediaVariant::w512:
            return 512;
        case api::MediaVariant::w1024:
            return 1024;
        case api::MediaVariant::w1920:
            return 1920;
        case api::MediaVariant::w3840:
            return 3840;
        case api::MediaVariant::orig:
            return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

std::vector<api::MediaVariant> variants_for(api::MediaKind kind) {
    if (kind == api::MediaKind::background || kind == api::MediaKind::screenshot) {
        return {api::MediaVariant::orig, api::MediaVariant::w1920, api::MediaVariant::w3840};
    }
    return {api::MediaVariant::orig};
}

std::optional<ImageSize> variant_size(api::MediaVariant variant, ImageSize source) {
    if (source.w <= 0 || source.h <= 0) {
        return std::nullopt;
    }
    const auto width = width_of(variant);
    if (!width) {
        const int side = std::max(source.w, source.h);
        if (side <= kOrigMaxSide) {
            return source;
        }
        return ImageSize{scaled(source.w, kOrigMaxSide, side), scaled(source.h, kOrigMaxSide, side)};
    }
    // Wariant szerokości: obraz węższy niż poprzedni próg nie potrzebuje większych wariantów.
    if (variant == api::MediaVariant::w3840 && source.w <= 1920) {
        return std::nullopt;
    }
    if (source.w <= *width) {
        return source;
    }
    return ImageSize{*width, scaled(source.h, *width, source.w)};
}

}  // namespace es::srv::domain
