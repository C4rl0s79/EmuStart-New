// Warianty grafik (ADR 0020): orig ≤ 2000 px po dłuższym boku, warianty szerokości, nigdy powiększanie.
#include "es/srv/domain/media.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::domain;
namespace api = es::api;

TEST_CASE("Warianty grafik: rodzaje i rozmiary", "[fast][media]") {
    CHECK(variants_for(api::MediaKind::cover) == std::vector{api::MediaVariant::orig});
    CHECK(variants_for(api::MediaKind::background) ==
          std::vector{api::MediaVariant::orig, api::MediaVariant::w1920, api::MediaVariant::w3840});

    CHECK(variant_size(api::MediaVariant::orig, {600, 900}) == ImageSize{600, 900});
    CHECK(variant_size(api::MediaVariant::orig, {3000, 4500}) == ImageSize{1333, 2000});
    CHECK(variant_size(api::MediaVariant::orig, {5000, 100}) == ImageSize{2000, 40});
    CHECK(variant_size(api::MediaVariant::orig, {20000, 1}) == ImageSize{2000, 1});  // co najmniej 1 px
    CHECK(variant_size(api::MediaVariant::w1920, {3840, 2160}) == ImageSize{1920, 1080});
    CHECK(variant_size(api::MediaVariant::w1920, {1280, 720}) == ImageSize{1280, 720});
    CHECK(variant_size(api::MediaVariant::w3840, {7680, 4320}) == ImageSize{3840, 2160});
    CHECK(variant_size(api::MediaVariant::w3840, {2560, 1440}) == ImageSize{2560, 1440});
    CHECK_FALSE(variant_size(api::MediaVariant::w3840, {1920, 1080}).has_value());
    CHECK_FALSE(variant_size(api::MediaVariant::orig, {0, 10}).has_value());
}
