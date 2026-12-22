// R2-04: round-trip każdego enumu z granicy i odrzucenie nieznanej wartości (bez wartości domyślnej).
// Pętla po wszystkich enumach powstaje z tego samego rejestru ES_API_ENUMS co same enumy.

#include "es/api/enums.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <set>
#include <string>
#include <string_view>

using namespace es::api;

namespace {

bool is_wire_charset(std::string_view s) {
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return !s.empty();
}

template <class E>
void check_enum(std::string_view type_name) {
    INFO("enum: " << std::string(type_name));
    REQUIRE(enum_count<E> >= 2);
    std::set<std::string_view> seen;
    for (std::size_t i = 0; i < enum_count<E>; ++i) {
        const auto value = static_cast<E>(i);
        const std::string_view name = to_string(value);
        INFO("wartość: " << i << " nazwa: " << std::string(name));
        REQUIRE_FALSE(name.empty());
        CHECK(is_wire_charset(name));
        CHECK(seen.insert(name).second);
        const auto parsed = parse<E>(name);
        REQUIRE(parsed.has_value());
        CHECK(*parsed == value);
    }
    // Nieznane nazwy dają nullopt, a nie wartość domyślną.
    CHECK_FALSE(parse<E>("nieistniejaca").has_value());
    CHECK_FALSE(parse<E>("").has_value());
    CHECK_FALSE(parse<E>(" ").has_value());
    CHECK_FALSE(parse<E>("0").has_value());
    const std::string first(to_string(static_cast<E>(0)));
    std::string upper = first;
    for (char& c : upper) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    if (upper != first) {
        CHECK_FALSE(parse<E>(upper).has_value());  // wielkość liter ma znaczenie
    }
    CHECK_FALSE(parse<E>(first + " ").has_value());
    CHECK_FALSE(parse<E>(" " + first).has_value());
    CHECK_FALSE(parse<E>(std::string_view(first.data(), first.size() - 1)).has_value());
    // Wartość spoza zakresu nie ma nazwy.
    CHECK(to_string(static_cast<E>(enum_count<E>)).empty());
    CHECK(to_string(static_cast<E>(255)).empty());
}

#define ES_TEST_CHECK_ENUM(Type, LIST) check_enum<Type>(#Type);

}  // namespace

TEST_CASE("Kazdy enum z granicy: round-trip to_string/parse i odrzucenie nieznanych nazw",
          "[fast][enums]"){ES_API_ENUMS(ES_TEST_CHECK_ENUM, ES_TEST_CHECK_ENUM)}

TEST_CASE("Liczba enumow i wybrane rozmiary zgodne z docs/spec/enums.md", "[fast][enums]") {
    STATIC_REQUIRE(enum_count<PackageKind> == 8);
    STATIC_REQUIRE(enum_count<InstallState> == 12);
    STATIC_REQUIRE(enum_count<ServerJobKind> == 13);
    STATIC_REQUIRE(enum_count<ErrorCode> == 19);
    STATIC_REQUIRE(enum_count<EventType> == 12);
    STATIC_REQUIRE(enum_count<EmulatorFamily> == 20);  // 6b-8a: + eden, citron, azahar, xenia, shadps4
    STATIC_REQUIRE(enum_count<MediaVariant> == 6);
}

TEST_CASE("Nazwy na drodze: slowa kluczowe C++ bez podkreslnika", "[fast][enums]") {
    CHECK(to_string(NetworkZone::private_) == "private");
    CHECK(to_string(NetworkZone::public_) == "public");
    CHECK(to_string(UpdatePolicy::auto_) == "auto");
    CHECK(to_string(UpdateApplyPolicy::auto_) == "auto");
    CHECK(to_string(VariantChoiceSource::default_) == "default");
    CHECK(to_string(RuntimeChoiceSource::default_) == "default");
    CHECK(parse<NetworkZone>("private") == NetworkZone::private_);
    CHECK_FALSE(parse<NetworkZone>("private_").has_value());
    CHECK(parse<UpdatePolicy>("auto") == UpdatePolicy::auto_);
}

TEST_CASE("OsPlatform::linux nie koliduje z makrem `linux`", "[fast][enums]") {
    CHECK(to_string(OsPlatform::linux) == "linux");
    CHECK(parse<OsPlatform>("linux") == OsPlatform::linux);
}

TEST_CASE("EventType: nazwa na drodze z kropka", "[fast][enums]") {
    CHECK(to_string(EventType::library_delta) == "library.delta");
    CHECK(to_string(EventType::library_resync_hint) == "library.resync_hint");
    CHECK(to_string(EventType::game_changed) == "game.changed");
    CHECK(to_string(EventType::media_changed) == "media.changed");
    CHECK(to_string(EventType::job_progress) == "job.progress");
    CHECK(to_string(EventType::gog_auth_required) == "gog.auth_required");
    CHECK(to_string(EventType::device_revoked) == "device.revoked");
    CHECK(to_string(EventType::device_enroll_requested) == "device.enroll_requested");
    CHECK(to_string(EventType::ping) == "ping");
    CHECK(parse<EventType>("library.delta") == EventType::library_delta);
    CHECK_FALSE(parse<EventType>("library_delta").has_value());
}

TEST_CASE("Wartosci liczbowe wynikaja z kolejnosci na liscie", "[fast][enums]") {
    CHECK(static_cast<int>(PackageKind::gog_game) == 0);
    CHECK(static_cast<int>(PackageKind::client_app) == 7);
    CHECK(static_cast<int>(ErrorCode::internal) == 18);
}

TEST_CASE("Maski bitowe: bit = pozycja w X-macro", "[fast][enums]") {
    CHECK(mask_bit(GameFlag::has_dlc) == 1u);
    CHECK(mask_bit(GameFlag::has_extras) == 2u);
    CHECK(mask_bit(GameFlag::multi_variant) == 16u);
    CHECK(mask_bit(RomVariantTag::translation) == 1u);
    CHECK(mask_bit(RomVariantTag::bad_dump) == (1u << 10));
    std::uint32_t all = 0;
    for (std::size_t i = 0; i < enum_count<RomVariantTag>; ++i) {
        const std::uint32_t bit = mask_bit(static_cast<RomVariantTag>(i));
        CHECK((all & bit) == 0u);
        all |= bit;
    }
    CHECK(all == (1u << enum_count<RomVariantTag>)-1u);
}
