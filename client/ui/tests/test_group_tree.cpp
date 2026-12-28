// Drzewo serii i kolekcji (7-7b).
#include "es/ui/group_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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

TEST_CASE("7-22: jedna gra na kilku platformach to nie seria", "[fast][client]") {
    auto items = games(11);
    const auto put = [&](int i, const char* title) { items[static_cast<std::size_t>(i)].title = title; };
    put(0, "Gra, The");  // ten sam tytuł, inny zapis
    put(1, "The Gra (Europe)");
    put(2, "Gra Nihon");  // inna nazwa, ta sama premiera
    put(3, "Czesc 1");    // jedna premiera, różne numery
    put(4, "Czesc 2");
    put(5, "Rok");  // różne gry
    put(6, "Inna");
    put(7, "Solo");
    put(8, "Solo");
    put(9, "Rok");
    put(10, "Rok");
    const auto dated = [](int i, const char* series, std::int64_t order) {
        auto g = game(i, {series});
        g.order = order;
        return g;
    };
    GroupTree t;
    t.build_series(items, {dated(0, "Platformy", 100),
                           dated(1, "Platformy", 0),
                           dated(2, "Platformy", 100),
                           dated(3, "Czesci", 200),
                           dated(4, "Czesci", 200),
                           dated(5, "Rozne", 1),
                           dated(6, "Rozne", 2),
                           dated(7, "Podseria", 0),
                           dated(8, "Podseria", 0),
                           dated(9, "Rozne", 1),
                           dated(10, "Rozne", 1),
                           {"series:Podseria", Names{"Rozne"}, {}, 0, false}});
    CHECK(tiles(t.level({}, kAll)) == std::vector<Path>{{"Czesci"}, {"Rozne"}});
    const auto inside = t.level({"Rozne"}, kAll);
    CHECK(inside.tiles.empty());
    CHECK(inside.games == std::vector{5, 6, 7, 8, 9, 10});  // obie platformy poziom wyżej
    auto search = kAll;
    search.found = [](int i) { return i == 6; };
    CHECK(t.level({}, search).tiles.size() == 1);  // jedno trafienie: seria dalej widoczna
}

TEST_CASE("7-25: gra bez serii dostaje ja od innych gier", "[fast][client]") {
    auto items = games(16);
    const auto put = [&](int i, const char* title) { items[static_cast<std::size_t>(i)].title = title; };
    put(0, "Alfa");
    put(1, "Alfa II");
    put(2, "Alfa (Japan)");    // rozpoznana bez serii: ten sam tytuł
    put(3, "Nihon / Alfa 3");  // jeszcze niesprawdzona: początek jednej z nazw
    put(4, "Alfa");            // gracz: bez serii
    put(5, "Beta 2");          // początek równy nazwie serii
    put(6, "Beta: Poczatek");
    put(7, "Gamma");  // ten sam tytuł, dwie różne serie: bez zgadywania
    put(8, "Gamma");
    put(9, "Gamma");
    put(10, "Alfa");  // demo na Amigę
    items[10].system_id = "amigawhddemos";
    put(11, "Delta");  // serię ustawił gracz: zostaje przy tej grze
    put(12, "Delta");
    put(13, "Epsilon 1");
    put(14, "Epsilon 2");
    put(15, "Epsilon 3");
    auto none = game(4, {});
    none.manual = true;
    auto own = game(11, {"Moja"});
    own.manual = true;
    GroupTree t;
    t.build_series(items,
                   {game(0, {"Alfa"}), game(1, {"Alfa"}), game(2, {}, {"Marka"}), none, game(6, {"Beta"}),
                    game(7, {"G1"}), game(8, {"G2"}), own, game(13, {"Eps", "X"}), game(14, {"Eps", "Y"})});
    CHECK(t.games({"Alfa"}) == std::vector{0, 1, 2, 3});
    CHECK(t.games({"Beta"}) == std::vector{5, 6});
    CHECK(t.games({"G1"}) == std::vector{7});
    CHECK(t.games({"G2"}) == std::vector{8});
    CHECK(t.games({"Moja"}) == std::vector{11});
    CHECK(t.games({"Eps"}) == std::vector{13, 14, 15});  // tylko to, co wspólne
    CHECK(t.games({"X"}) == std::vector{13});
    CHECK_FALSE(t.has({"Marka"}));  // gra 2 ma już serię
}

TEST_CASE("7-27: seria dzieli sie na wezsze serie i swiaty", "[fast][client]") {
    auto items = games(14);
    const auto put = [&](int i, const char* title) { items[static_cast<std::size_t>(i)].title = title; };
    const char* const titles[] = {"Zamek",
                                  "Wieza",
                                  "Most",
                                  "Lochy",
                                  "Las",
                                  "Rzeka",
                                  "Statek",
                                  "Port",
                                  "Morze",
                                  "Burza",
                                  "Marka - Zamek - Opis",
                                  "Zamek",
                                  "Obcy",
                                  "Inne - Zamek"};
    for (int i = 0; i < 14; ++i) {
        put(i, titles[i]);
    }
    auto own = game(11, {"Moja"});  // gracz: bez nowych grup mimo tego samego tytułu
    own.manual = true;
    GroupTree t;
    t.build_series(items, {game(0, {"Wielka Marka"}, {"Kraina"}),
                           game(1, {"Wielka Marka"}, {"Kraina"}),
                           game(2, {"Wielka Marka", "Marka"}, {"Kraina", "Rycerze"}),
                           game(3, {"Wielka Marka", "Marka"}, {"Kraina", "Rycerze"}),
                           game(4, {"Wielka Marka", "Marka"}),
                           game(5, {"Marka"}),
                           game(6, {"Marka"}),
                           game(7, {"Marka"}),
                           game(8, {"Marka"}),
                           game(9, {"Marka"}),
                           game(10, {"Marka"}),
                           own,
                           game(12, {"Druga"}),
                           game(13, {"Druga"}),
                           {"series:Wielka Marka", Names{"Marka"}, {}, 0, false},
                           {"series:Kraina", Names{"Marka"}, {}, 0, false}});

    // Kraina jest i w węższej serii, i obok niej ze wszystkimi swoimi grami.
    CHECK(tiles(t.level({"Marka"}, kAll)) ==
          std::vector<Path>{{"Marka", "Kraina"}, {"Marka", "Wielka Marka"}});
    const auto inside = t.level({"Marka", "Wielka Marka"}, kAll);
    CHECK(tiles(inside) == std::vector<Path>{{"Marka", "Wielka Marka", "Kraina"}});
    CHECK(inside.games == std::vector{4});
    CHECK(tiles(t.level({"Marka", "Wielka Marka", "Kraina"}, kAll)) ==
          std::vector<Path>{{"Marka", "Wielka Marka", "Kraina", "Rycerze"}});
    CHECK(t.games({"Marka", "Kraina"}) == std::vector{0, 1, 2, 3, 10});  // 10: część tytułu
    CHECK(t.games({"Moja"}) == std::vector{11});
    CHECK(t.games({"Druga"}) == std::vector{12, 13});  // ta sama część tytułu, seria niespokrewniona
}

TEST_CASE("7-27: brakujace nalezy do", "[fast][client]") {
    auto items = games(5);
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].title = std::string(1, static_cast<char>('A' + i));
    }
    GroupTree t;
    t.build_series(items, {game(0, {"Nowa Seria", "Seria"}), game(1, {"Nowa Seria", "Seria"}),
                           game(2, {"Seria"}), game(3, {"Seria", "Obca"}), game(4, {"Obca"})});
    CHECK(tiles(t.level({}, kAll)) == std::vector<Path>{{"Obca"}, {"Seria"}});
    CHECK(tiles(t.level({"Seria"}, kAll)) == std::vector<Path>{{"Seria", "Nowa Seria"}});
    CHECK_FALSE(t.has({"Nowa Seria"}));
}

TEST_CASE("7-27: wielki swiat dzieli serie, obca seria nie", "[fast][client]") {
    auto items = games(20);
    std::vector<es::api::GameSeries> s{{"series:Seria", Names{"Marka"}, {}, 0, false},
                                       {"series:Swiat", Names{"Marka"}, {}, 0, false}};
    for (int i = 0; i < 20; ++i) {
        items[static_cast<std::size_t>(i)].title = std::string(1, static_cast<char>('A' + i));
        // 0-4: seria, z tego 0-1 w większym świecie; 5-12 sam świat; 13-19 obca seria, 4 i 13 łączą obie
        s.push_back(i < 2    ? game(i, {"Seria"}, {"Swiat"})
                    : i < 5  ? game(i, i == 4 ? Names{"Seria", "Obca"} : Names{"Seria"})
                    : i < 13 ? game(i, {}, {"Swiat"})
                             : game(i, i == 13 ? Names{"Seria", "Obca"} : Names{"Obca"}));
    }
    GroupTree t;
    t.build_series(items, s);
    CHECK(tiles(t.level({"Marka"}, kAll)) == std::vector<Path>{{"Marka", "Seria"}, {"Marka", "Swiat"}});
    CHECK(tiles(t.level({"Marka", "Seria"}, kAll)) == std::vector<Path>{{"Marka", "Seria", "Swiat"}});
    CHECK(t.games({"Marka", "Swiat"}).size() == 10);
    CHECK(tiles(t.level({"Obca"}, kAll)).empty());
}

TEST_CASE("Serie: petla w danych i wiele swiatow nie wieszaja programu", "[fast][client]") {
    GroupTree t;
    std::vector<es::api::GameSeries> loop{game(0, {"A"}),
                                          game(1, {"A"}),
                                          {"series:A", Names{"B"}, {}, 0, false},
                                          {"series:B", Names{"A"}, {}, 0, false}};
    t.build_series(games(2), loop);
    CHECK(tiles(t.level({}, kAll)) == std::vector<Path>{{"A"}});  // 8-51: B nie ma własnych gier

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

TEST_CASE("Serie: 8-10 jedyna podgrupa obok gier o zgadnietej serii znika", "[fast][client]") {
    auto items = games(6);
    items[0].title = "Alfa";
    items[1].title = "Alfa II";
    items[2].title = "Alfa 2000";
    items[3].title = "Alfa - Wydanie obce";  // serwis nie zna, seria z tytułu
    items[4].title = "Alfa - Inne wydanie";
    items[5].title = "Beta";
    const std::vector series{game(0, {"Alfa"}, {"Swiat Alfy"}), game(1, {"Alfa"}, {"Swiat Alfy"}),
                             game(3, {}), game(4, {})};
    GroupTree t;
    t.build_series(items, series);
    auto top = t.level({}, kAll);
    REQUIRE(top.tiles.size() == 1);
    CHECK(top.tiles[0].games.size() == 5);
    CHECK(t.level(top.tiles[0].path, kAll).tiles.empty());
    CHECK(t.level(top.tiles[0].path, kAll).games == std::vector{0, 1, 2, 3, 4});

    // Gra potwierdzona przez serwis stoi poza podgrupą, więc podgrupa zostaje.
    auto confirmed = series;
    confirmed.push_back(game(2, {"Alfa"}));
    t.build_series(items, confirmed);
    top = t.level({}, kAll);
    REQUIRE(top.tiles.size() == 1);
    CHECK(t.level(top.tiles[0].path, kAll).tiles.size() == 1);
}

TEST_CASE("Serie: 8-27 jedna seria mimo roznej pisowni nazwy", "[fast][client]") {
    GroupTree t;
    t.build_series(games(6), {game(0, {"Swiat"}),
                              game(1, {"Swiat"}),
                              game(2, {"The Swiat"}),
                              game(3, {"SWIAT"}, {"Swiat video games"}),
                              game(4, {"Inna"}),
                              game(5, {"Inna"}),
                              {"series:The Swiat", Names{"Swiat"}, {}, 0, false}});
    const auto top = t.level({}, kAll);
    CHECK(tiles(top) == std::vector<Path>{{"Inna"}, {"Swiat"}});
    CHECK(t.level({"Swiat"}, kAll).games == std::vector{0, 1, 2, 3});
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

TEST_CASE("Serie: 8-51 kafel powtorzony wewnatrz innego nie stoi drugi raz na gorze", "[fast][client]") {
    auto items = games(10);
    const char* const titles[] = {"Zamek", "Wieza",  "Most", "Lochy", "Las",
                                  "Rzeka", "Statek", "Port", "Morze", "Burza"};
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].title = titles[i];
    }
    GroupTree t;
    t.build_series(items, {game(0, {"Marka"}, {"Seria od"}),
                           game(1, {"Marka"}, {"Seria od"}),
                           game(2, {"Marka"}, {"Seria od"}),
                           game(3, {"Marka"}),
                           game(4, {"Marka"}),
                           game(5, {"Marka"}),
                           game(6, {"Marka"}),
                           game(7, {"Inna"}, {"Seria poza"}),
                           game(8, {"Inna"}, {"Seria poza"}),
                           game(9, {}, {"Seria poza"}),
                           {"series:Inna", Names{"Marka"}, {}, 0, false}});
    const auto top = tiles(t.level({}, kAll));
    CHECK(std::ranges::none_of(top, [](const Path& p) { return p.back() == "Seria od"; }));
    CHECK(t.has({"Marka", "Seria od"}));
    CHECK(t.games({"Marka"}).size() >= 7);
    // Ma grę, której w większym nie ma: zostaje na górze.
    CHECK(t.has({"Seria poza"}));
}

TEST_CASE("Serie: 8-51 inna pisownia nie wklada marki pod mniejsza serie", "[fast][client]") {
    GroupTree t;
    auto items = games(8);
    const char* const titles[] = {"Zamek", "Wieza", "Most", "Lochy", "Las", "Rzeka", "Statek", "Port"};
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].title = titles[i];
    }
    t.build_series(items, {game(0, {"Marvel"}),
                           game(1, {"Marvel"}),
                           game(2, {}, {"Marvel"}),
                           game(3, {}, {"Marvel"}),
                           game(4, {"Punisher"}, {"Marvel"}),
                           game(5, {"Punisher"}, {"Marvel"}),
                           game(6, {"P"}),
                           game(7, {"P"}),
                           {"series:marvel", Names{"Punisher"}, {}, 0, false},
                           {"series:P", Names{"P RPG"}, {}, 0, false},
                           {"series:P RPG", Names{"P video games"}, {}, 0, false}});
    CHECK(tiles(t.level({}, kAll)) == std::vector<Path>{{"Marvel"}, {"P"}});
    CHECK(t.has({"Marvel", "Punisher"}));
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
