// Mapowanie pada: przyciski na akcje, drążek z martwą strefą i powtarzaniem.
#include "es/ui/pad_mapping.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::ui;
using namespace std::chrono_literals;

TEST_CASE("Pad: przyciski na akcje interfejsu", "[fast][client]") {
    CHECK(action_of(PadButton::a) == PadAction::accept);
    CHECK(action_of(PadButton::b) == PadAction::back);
    CHECK(action_of(PadButton::start) == PadAction::menu);
    CHECK(action_of(PadButton::lb) == PadAction::prev);
    CHECK(action_of(PadButton::rb) == PadAction::next);
    CHECK(action_of(PadButton::left) == PadAction::left);
    CHECK_FALSE(action_of(PadButton::x).has_value());
}

TEST_CASE("Pad: drazek - martwa strefa, os dominujaca, powtarzanie", "[fast][client]") {
    StickRepeat s;
    const auto t0 = StickRepeat::Clock::time_point{} + 1s;
    CHECK_FALSE(s.update(8000, -9000, t0).has_value());  // w martwej strefie
    CHECK(s.update(30000, 10000, t0) == PadAction::right);
    CHECK_FALSE(s.update(30000, 10000, t0 + 300ms).has_value());  // przed opóźnieniem
    CHECK(s.update(30000, 10000, t0 + 400ms) == PadAction::right);
    CHECK_FALSE(s.update(30000, 10000, t0 + 450ms).has_value());
    CHECK(s.update(30000, 10000, t0 + 520ms) == PadAction::right);  // co 120 ms
    CHECK_FALSE(s.update(30000, 10000, t0 + 525ms).has_value());
    CHECK(s.update(12000, -31000, t0 + 530ms) == PadAction::up);  // zmiana kierunku od razu
    CHECK_FALSE(s.update(0, 0, t0 + 540ms).has_value());          // puszczony
    CHECK(s.update(-32768, 0, t0 + 550ms) == PadAction::left);    // skrajne wychylenie bez przepełnienia
    // Przytrzymany kierunek przyspiesza do ok. 30 kroków na sekundę (6b-18).
    int steps = 0;
    for (auto t = 551ms; t <= 2550ms; t += 1ms) {
        steps += s.update(-32768, 0, t0 + t).has_value() ? 1 : 0;
    }
    CHECK(steps > 40);
    CHECK(steps < 60);
}
