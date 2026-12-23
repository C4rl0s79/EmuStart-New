// Drzewo serii i kolekcji (7-7b).
#include "es/ui/group_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>

using es::ui::GroupTree;
using Names = std::vector<std::string>;
using Path = GroupTree::Path;

namespace {

std::vector<es::api::LibraryItem> games(int n) {
    std::vector<es::api::LibraryItem> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)].id = "gog:" + std::to_string(i);
    }
    return out;
}

es::api::GameSeries game(int i, Names series, Names groups = {}) {
    return {"gog:" + std::to_string(i), std::move(series), std::move(groups), 0, false};
}

const GroupTree::Rules kAll{.shown = [](int) { return true; },
                            .found = [](int) { return true; },
                            .named = [](const std::string&) { return false; }};

std::vector<Path> tiles(const GroupTree::Level& level) {
    std::vector<Path> out;
    for (const auto& t : level.tiles) {
        out.push_back(t.path);
    }
    return out;
}

}  // namespace

TEST_CASE("Serie: swiat, podserie, pojedyncze gry i jedyna podgrupa", "[fast][client]") {
    GroupTree t;
    t.build_series(games(10), {game(0, {"A"}, {"Swiat"}),
                               game(1, {"A"}, {"Swiat"}),
                               game(2, {"A"}),
                               game(3, {"B"}, {"Swiat"}),
                               game(4, {"B"}, {"Swiat"}),
                               game(5, {"C"}, {"Swiat"}),
                               game(6, {}, {"Swiat"}),
                               game(7, {"Sama"}),
                               game(8, {"D"}),
                               game(9, {"D"}),
                               {"series:D", Names{"Marka"}, {}, 0, false}});
    const auto top = t.level({}, kAll);
    // „Sama” ma jedną grę: nie ma kafla. „Marka” ma tylko podserię D: kafel prowadzi od razu do niej.
    CHECK(tiles(top) == std::vector<Path>{{"Marka", "D"}, {"Swiat"}});
    CHECK(top.games.empty());
    CHECK(top.tiles[1].games == std::vector{0, 1, 2, 3, 4, 5, 6});  // gra 2 idzie za serią A
    const auto world = t.level({"Swiat"}, kAll);
    CHECK(tiles(world) == std::vector<Path>{{"Swiat", "A"}, {"Swiat", "B"}});
    CHECK(world.games == std::vector{5, 6});  // jedyna gra serii C stoi poziom wyżej
    CHECK(t.games({"Swiat"}).size() == 7);
    CHECK_FALSE(t.has({"Swiat", "D"}));

    auto odd = kAll;
    odd.shown = [](int i) { return i % 2 == 1; };
    CHECK(t.level({}, odd).tiles.size() == 1);
}

TEST_CASE("Serie: petla w danych i wiele swiatow nie wieszaja programu", "[fast][client]") {
    GroupTree t;
    std::vector<es::api::GameSeries> loop{game(0, {"A"}),
                                          game(1, {"A"}),
                                          {"series:A", Names{"B"}, {}, 0, false},
                                          {"series:B", Names{"A"}, {}, 0, false}};
    t.build_series(games(2), loop);
    CHECK(tiles(t.level({}, kAll)) == std::vector<Path>{{"B", "A"}});

    std::vector<es::api::GameSeries> wide{game(0, {"0"}), game(1, {"0"})};
    for (int layer = 0; layer < 30; ++layer) {  // 4^30 dróg do góry
        for (int i = 0; i < 4; ++i) {
            Names up;
            for (int j = 0; j < 4; ++j) {
                up.push_back(std::to_string(((layer + 1) * 4) + j));
            }
            wide.push_back({"series:" + std::to_string((layer * 4) + i), up, {}, 0, false});
        }
    }
    t.build_series(games(2), wide);
    CHECK(t.level({}, kAll).tiles.size() <= 64);
}

TEST_CASE("Kolekcje: wielkosc liter, usuniete wpisy i jedna gra", "[fast][client]") {
    GroupTree t;
    t.build_collections(games(3), {{"RPG", "gog:0", true},
                                   {"rpg", "gog:1", true},
                                   {"RPG", "gog:2", false},
                                   {"Jedna", "gog:2", true},
                                   {"Obca", "gog:99", true}});
    const auto top = t.level({}, kAll);
    CHECK(tiles(top) == std::vector<Path>{{"Jedna"}, {"RPG"}});
    CHECK(top.tiles[1].games == std::vector{0, 1});
}

TEST_CASE("Serie: 40 tys. gier", "[fast][client]") {
    std::vector<es::api::GameSeries> s;
    for (int i = 0; i < 40'000; ++i) {
        s.push_back(game(i, {"Seria " + std::to_string(i / 5)}, {"Marka " + std::to_string(i / 100)}));
    }
    const auto items = games(40'000);
    const auto from = std::chrono::steady_clock::now();
    GroupTree t;
    t.build_series(items, s);
    const auto built = std::chrono::steady_clock::now();
    const auto level = t.level({}, kAll);
    const auto done = std::chrono::steady_clock::now();
    CHECK(level.tiles.size() == 400);
    const auto ms = [](auto d) { return std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); };
    WARN("budowa " << ms(built - from) << " ms, poziom " << ms(done - built) << " ms");
}
