#include "es/srv/domain/extras.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string_view>
#include <utility>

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
        {"Big add-on", "game add-ons", 2'000'000'000, ExtrasClass::goodies},  // 5c-12: bez reguły rozmiaru
        {"Neverwinter Nights HD Art Pack 1.0 all OS zip", "game add-ons", 1'572'000'000,
         ExtrasClass::goodies},
        {"Neverwinter Nights HD Art Pack 1.0 Windows installer", "game add-ons", 1'065'000'000,
         ExtrasClass::installer},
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
        CHECK(classify_extra(c.name, c.type) == c.want);
    }
    using es::srv::domain::default_decision;
    constexpr std::uint64_t kMb = 1'000'000;
    constexpr std::uint64_t kGame = 60'000 * kMb;
    // 5c-12: przyklady uzytkownika (W3, Cyberpunk, NWN:EE) - stare wersje czekaja, reszta pobierana.
    const std::pair<std::string_view, std::uint64_t> pending[] = {
        {"Witcher 3 GOTY Classic Part1", 1},
        {"Witcher 3 GOTY Classic Part2", 4095},
        {"Witcher 3 GOTY Classic PL Language Patch Part2", 1500},
        {"Witcher 3 Complete Edition Next-gen part 1", 20480},
        {"Cyberpunk 2077 Legacy 1.63", 115926},
        {"Neverwinter Nights HD Art Pack 1.0 all OS zip", 1572},  // numer wersji: decyzja administratora
        {"Gra v2.1", 10},
        {"Gra, część 2", 10},
        {"Original DOS version", 10},
        {"Bez nazwy wersji", 15000},  // >= 25% gry
    };
    for (const auto& [name, mb] : pending) {
        INFO(name);
        CHECK(default_decision(name, mb * kMb, kGame) == ExtrasDecision::pending);
    }
    const std::pair<std::string_view, std::uint64_t> include[] = {
        {"Goodies Pack (Polish)", 1340},
        {"HD videos (8)", 1300},
        {"Soundtrack (WAV)", 1240},
        {"Posters (29)", 1340},
        {"Cyberpunk 2077 Sourcebook (Polish)", 26},
        {"Hearts of Stone soundtrack (FLAC and MP3)", 215},
        {"Patch 1.1", 50},                 {"Update 1.04", 50},
        {"Polish language pack", 500},
        {"Offline backup installer", 900}};
    for (const auto& [name, mb] : include) {
        INFO(name);
        CHECK(default_decision(name, mb * kMb, kGame) == ExtrasDecision::include);
    }
    CHECK(default_decision("Duzy plik", 50'000 * kMb, 0) == ExtrasDecision::include);  // rozmiar gry nieznany
    CHECK(es::srv::domain::included(ExtrasDecision::include_admin));
    CHECK_FALSE(es::srv::domain::included(ExtrasDecision::exclude_admin));
}
