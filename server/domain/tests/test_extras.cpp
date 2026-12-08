#include "es/srv/domain/extras.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

using es::api::ExtrasClass;
using es::api::ExtrasDecision;
using es::srv::domain::classify_extra;

TEST_CASE("ExtrasClassifier: dodatki wlaczone, stare wersje, latki i instalatory wykluczone",
          "[fast][domain][extras]") {
    struct Case {
        std::string_view name;
        std::string_view type;
        std::uint64_t size;
        ExtrasClass want;
    };
    const Case cases[] = {
        {"Manual", "manuals", 7'340'032, ExtrasClass::manual},
        {"Official Strategy Guide", "guides & reference", 56'623'104, ExtrasClass::manual},
        {"Soundtrack (MP3)", "audio", 100'000'000, ExtrasClass::soundtrack},
        {"Wallpapers", "wallpapers", 9'437'184, ExtrasClass::wallpaper},
        {"Artwork", "artworks", 1'000, ExtrasClass::artwork},
        {"Avatars", "avatars", 1'000, ExtrasClass::artwork},
        {"Making-of video", "video", 1'000, ExtrasClass::video},
        {"Map editor", "game add-ons", 50'000'000, ExtrasClass::goodies},
        {"Fallout Classic", "game add-ons", 500'000, ExtrasClass::game_version},
        {"Original DOS Version", "game add-ons", 1'000, ExtrasClass::game_version},
        {"Game (DOS version)", "game add-ons", 1'000, ExtrasClass::game_version},
        {"Floppy version", "goodies", 1'000, ExtrasClass::game_version},
        {"Original Game", "goodies", 1'000, ExtrasClass::game_version},
        {"HD pack Part 2", "game add-ons", 1'000, ExtrasClass::game_version},
        {"Big add-on", "game add-ons", 2'000'000'000, ExtrasClass::game_version},
        {"ROM files", "goodies", 1'000, ExtrasClass::game_version},
        {"Romance artbook", "artworks", 1'000, ExtrasClass::artwork},  // „rom” tylko jako słowo
        {"Polish language pack", "goodies", 1'000, ExtrasClass::language_patch},
        {"Patch 1.2", "goodies", 1'000, ExtrasClass::patch},
        {"Hotfix", "goodies", 1'000, ExtrasClass::patch},
        {"Offline backup installer", "goodies", 1'000, ExtrasClass::installer},
        {"Something", "unknown type", 1'000, ExtrasClass::other},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        CHECK(classify_extra(c.name, c.type, c.size) == c.want);
    }
    CHECK(es::srv::domain::default_decision(ExtrasClass::patch) == ExtrasDecision::exclude_auto);
    CHECK(es::srv::domain::default_decision(ExtrasClass::other) == ExtrasDecision::include);
    CHECK(es::srv::domain::executable_file("setup_game.EXE"));
    CHECK(es::srv::domain::executable_file("data.bin"));
    CHECK_FALSE(es::srv::domain::executable_file("manual.pdf"));
    CHECK(es::srv::domain::included(ExtrasDecision::include_admin));
    CHECK_FALSE(es::srv::domain::included(ExtrasDecision::exclude_admin));
}
