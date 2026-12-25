// Miejsce Decka w kolejności okien: tuż nad pulpitem.
#include "es/ui/deck_layer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>

using namespace es::ui;
using Kind = DeckPlace::Kind;

TEST_CASE("Deck: okno tuz nad pulpitem", "[fast][client]") {
    constexpr std::uintptr_t own = 9;
    const std::array covered{TopWindow{1, false, true}, TopWindow{2, true, true},
                             TopWindow{own, false, true}};
    CHECK(under_desktop(covered, own));
    CHECK(deck_place(covered, own).kind == Kind::below);
    CHECK(deck_place(covered, own).after == 1);

    const std::array good{TopWindow{1, false, true}, TopWindow{own, false, true}, TopWindow{2, true, true}};
    CHECK_FALSE(under_desktop(good, own));
    CHECK(deck_place(good, own).kind == Kind::stay);
}

TEST_CASE("Deck: ukryta warstwa pulpitu sie nie liczy", "[fast][client]") {
    constexpr std::uintptr_t own = 9;
    const std::array order{TopWindow{2, true, false}, TopWindow{own, false, true}, TopWindow{1, false, true},
                           TopWindow{3, true, true}};
    CHECK_FALSE(under_desktop(order, own));
    CHECK(deck_place(order, own).after == 1);
}

TEST_CASE("Deck: pulpit na samej gorze i brak pulpitu", "[fast][client]") {
    constexpr std::uintptr_t own = 9;
    const std::array top{TopWindow{2, true, true}, TopWindow{own, false, true}};
    CHECK(deck_place(top, own).kind == Kind::top);
    const std::array none{TopWindow{own, false, true}, TopWindow{1, false, true}};
    CHECK(deck_place(none, own).kind == Kind::none);
    CHECK_FALSE(under_desktop(none, own));
}
