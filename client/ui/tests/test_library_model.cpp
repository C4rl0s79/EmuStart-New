// Kafelek serii (8-6): skąd bierze się logo i ilustracja.
#include "es/ui/library_model.hpp"
#include "es/ui/problem_log.hpp"

#include <QCoreApplication>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

using es::ui::LibraryModel;

TEST_CASE("Biblioteka: ulubione, zmiana gracza, znikajacy system i kolekcje", "[fast][client]") {
    using es::api::GameSource;
    LibraryModel library;
    es::ui::SourcesModel sources;
    es::ui::LibraryNavigation nav(library, sources);
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    std::vector<es::api::LibraryItem> games;
    const auto add = [&](GameSource source, const std::string& id) {
        auto& g = games.emplace_back();
        g.id = g.title = g.sort_title = id;
        g.source = source;
        if (source == GameSource::emu) {
            g.system_id = id;
        }
        groups->collections.push_back({"ULUBIONE", id, true});
    };
    add(GameSource::gog, "gog");
    add(GameSource::steam, "steam");
    for (const auto* system : {"xbox", "amiga", "neogeo", "mame", "fbneo", "unknown"}) {
        add(GameSource::emu, system);
    }
    library.setItems(games);
    library.setGroups(groups);
    nav.setTree(false);  // TV: dwa poziomy
    REQUIRE(nav.count() == 8);
    CHECK(nav.gamesAt(nav.rowOf("")) == 8);
    CHECK(nav.gamesAt(nav.rowOf("fav:")) == 8);
    CHECK(nav.gamesAt(nav.rowOf("grp:collections")) == 1);
    CHECK(nav.gamesAt(nav.rowOf("fam:pc")) == 2);
    CHECK(nav.gamesAt(nav.rowOf("fam:console")) == 1);
    CHECK(nav.gamesAt(nav.rowOf("fam:computer")) == 1);
    CHECK(nav.gamesAt(nav.rowOf("fam:arcade")) == 3);
    for (int i = 0; i < nav.count(); ++i) {
        const int expected = nav.gamesAt(i);
        const bool category = nav.keyAt(i).startsWith("fam:");
        nav.choose(i);
        CHECK(nav.depth() == (category ? 1 : 2));
        if (category) {
            CHECK(nav.position() == 0);
            CHECK(nav.labelAt(0).startsWith("Wszystkie "));
            nav.choose(0);
            CHECK(nav.depth() == 2);
        }
        CHECK(library.count() == expected);
        while (nav.back()) {
        }
        CHECK(nav.depth() == 0);
        CHECK(nav.position() == i);
    }
    nav.choose(nav.rowOf("fam:arcade"));
    CHECK(nav.rowOf("sys:neogeo") == -1);
    REQUIRE(nav.back());
    nav.choose(nav.rowOf("fav:"));
    library.setSearch("neo");
    CHECK(library.count() == 2);
    CHECK(nav.gamesAt(nav.position()) == 2);
    auto changed = std::make_shared<es::ui::LibraryGroups>(*groups);
    changed->collections[4].member = false;
    library.setGroups(changed);
    CHECK(library.count() == 1);
    CHECK(nav.gamesAt(nav.position()) == 1);
    nav.reset();
    CHECK(library.search().isEmpty());
    CHECK(nav.depth() == 0);
    nav.choose(nav.rowOf("fam:console"));
    nav.choose(nav.rowOf("sys:xbox"));
    CHECK(library.count() == 1);
    CHECK(nav.place() == QString::fromUtf8("Konsole › XBOX"));
    library.setHidden({"sys:xbox"});
    CHECK(nav.position() == 0);
    CHECK(library.filter() == "fam:console");
    CHECK(library.count() == 0);
    nav.reset();
    library.setGroups(std::make_shared<es::ui::LibraryGroups>());
    nav.choose(nav.rowOf("grp:collections"));
    CHECK(library.count() == 0);
}

TEST_CASE("8-93: stale menu pulpitu i filtr platformy w ulubionych", "[fast][client]") {
    using es::api::GameSource;
    LibraryModel library;
    es::ui::SourcesModel sources;
    es::ui::LibraryNavigation nav(library, sources);
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    std::vector<es::api::LibraryItem> games;
    for (const auto* system : {"xbox", "snes", "amiga", ""}) {
        auto& g = games.emplace_back();
        g.id = g.title = g.sort_title = *system == '\0' ? "gog" : system;
        g.source = *system == '\0' ? GameSource::gog : GameSource::emu;
        if (*system != '\0') {
            g.system_id = system;
        }
        groups->collections.push_back({"ulubione", g.id, true});
    }
    library.setItems(games);
    library.setGroups(groups);
    REQUIRE(nav.count() == 8);
    nav.choose(nav.rowOf("fam:console"));
    CHECK(library.count() == 2);
    CHECK(nav.count() == 10);  // platformy pod kategorią, reszta menu zostaje
    CHECK(nav.rowOf("sys:snes") == nav.rowOf("fam:console") + 1);
    CHECK(nav.data(nav.index(nav.rowOf("sys:snes")), es::ui::LibraryNavigation::ChildRole).toBool());
    CHECK_FALSE(nav.data(nav.index(nav.rowOf("fam:console")), es::ui::LibraryNavigation::ChildRole).toBool());
    CHECK(library.facet("platform").isEmpty());
    nav.choose(nav.rowOf("sys:snes"));
    CHECK(library.count() == 1);
    CHECK(nav.keyAt(nav.position()) == "sys:snes");
    nav.setTree(false);  // przejście na TV i z powrotem nie gubi miejsca
    CHECK(nav.count() == 3);
    CHECK(nav.keyAt(nav.position()) == "sys:snes");
    nav.setTree(true);
    CHECK(nav.count() == 10);
    CHECK_FALSE(nav.back());

    nav.choose(nav.rowOf("fav:"));
    CHECK(nav.count() == 8);
    CHECK(library.facet("platform").size() == 7);  // 3 kategorie i 4 platformy
    library.setPlatform("fam:console");
    CHECK(library.count() == 2);
    CHECK(nav.gamesAt(nav.position()) == 2);
    CHECK(library.facetLabel("platform", "fam:console") == "Konsole");
    library.setPlatform("src:gog");
    CHECK(library.count() == 1);
    CHECK(library.activeFilters() == 1);
    library.clearFilters();
    CHECK(library.count() == 4);
}

TEST_CASE("Biblioteka: 35137 gier i zmiana widocznosci bez zmiany kategorii", "[fast][client]") {
    LibraryModel library;
    es::ui::SourcesModel sources;
    es::ui::LibraryNavigation nav(library, sources);
    std::vector<es::api::LibraryItem> games(35137);
    int number = 0;
    for (auto& g : games) {
        g.id = g.title = g.sort_title = std::to_string(++number);
        g.source = es::api::GameSource::steam;
    }
    library.setItems(std::move(games));
    nav.choose(nav.rowOf("fam:pc"));
    nav.choose(nav.rowOf("src:steam"));
    REQUIRE(library.count() == 35137);
    library.setInstalled({"1", "3"});
    library.setShow("installed");
    CHECK(nav.gamesAt(nav.position()) == 2);
    CHECK(library.count() == 2);
    CHECK(nav.keyAt(nav.position()) == "src:steam");
}

TEST_CASE("Kafelek serii: logo gry o nazwie serii, ilustracja z paczki albo wedlug gatunku",
          "[fast][client]") {
    const auto item = [](const char* id, const char* title, std::vector<std::string> genres,
                         std::optional<int> year = {}) {
        es::api::LibraryItem g;
        g.id = id;
        g.title = title;
        g.sort_title = title;
        g.genres = std::move(genres);
        g.year = year;
        return g;
    };
    LibraryModel m;
    m.setItems({item("gog:1", "The Saga: Powrót", {"Racing"}), item("gog:2", "Saga", {"Racing"}),
                item("gog:3", "Sagarmatha", {"Puzzle"}), item("gog:4", "Inna gra", {}),
                item("gog:5", "Jeszcze inna", {}), item("gog:6", "Saga 3", {"Racing"}, 1995),
                item("gog:7", "Saga 2 - Dalej", {"Racing"}, 1991)});
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (const char* id : {"gog:1", "gog:2", "gog:3", "gog:6", "gog:7"}) {
        groups->series.push_back({id, std::vector<std::string>{"Saga"}, {}, 0, false});
    }
    for (const char* id : {"gog:4", "gog:5"}) {
        groups->series.push_back({id, std::vector<std::string>{"Obca"}, {}, 0, false});
    }
    m.setGroups(groups);
    m.setFilter("grp:series");
    REQUIRE(m.count() == 2);
    const auto logo = [&](const char* name) {
        return m.get(m.rowOf(QStringLiteral("grp:") + name)).value("logo").toString();
    };
    const std::string a(64, 'a');
    const std::string b(64, 'b');
    const std::string c(64, 'c');

    m.setArt({}, {{"gog:1", a}, {"gog:2", b}, {"gog:3", c}, {"gog:4", c}});
    CHECK(logo("Saga") == "image://es/" + QString::fromStdString(b));
    CHECK(logo("Obca").isEmpty());  // żaden tytuł nie jest nazwą serii: napis zamiast obcego logo
    m.setArt({}, {{"gog:1", a}, {"gog:3", c}});
    CHECK(logo("Saga") == "image://es/" + QString::fromStdString(a));  // 8-9: nazwa całym słowem w tytule
    m.setArt({}, {{"gog:3", c}});
    CHECK(logo("Saga").isEmpty());
    m.setArt({}, {{"gog:6", c}, {"gog:7", b}, {"gog:1", a}});
    CHECK(logo("Saga") == "image://es/" + QString::fromStdString(b));  // najwcześniejsza; bez roku na końcu

    const auto saga = m.get(m.rowOf("grp:Saga"));
    CHECK(saga.value("wide").toBool());
    CHECK(saga.value("cover").toString() == "qrc:/emustart/series/racing.jpg");
    CHECK(m.get(m.rowOf("grp:Obca")).value("cover").toString() == "qrc:/emustart/series/action.jpg");
    m.setSeriesArt({{es::ui::title_words("The SAGA"), QString::fromStdString(a)}});
    CHECK(m.get(m.rowOf("grp:Saga")).value("cover").toString() == "image://es/" + QString::fromStdString(a));
}

TEST_CASE("8-24: odswiezenie biblioteki nie pokazuje pustej listy", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items(3);
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].id = "gog:" + std::to_string(i);
        items[i].title = items[i].sort_title = "Gra " + std::to_string(i);
    }
    std::vector<int> seen;
    int fresh = 0;
    QObject::connect(&m, &LibraryModel::modelReset, [&] { seen.push_back(m.count()); });
    QObject::connect(&m, &LibraryModel::dataChanged, [&] { ++fresh; });
    m.setItems(items);
    m.setItems(items);
    items.pop_back();
    m.setItems(items);
    CHECK(seen == std::vector<int>{3, 2});
    CHECK(fresh == 1);  // 8-25: te same gry nie przeładowują listy
}

TEST_CASE("8-84: serie w kategorii maja tylko jej gry", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items;
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (int i = 0; i < 6; ++i) {
        es::api::LibraryItem g;
        const bool snes = i >= 3;
        g.id = snes ? "emu:snes:" + std::to_string(i) : "gog:" + std::to_string(i);
        g.source = snes ? es::api::GameSource::emu : es::api::GameSource::gog;
        if (snes) {
            g.system_id = "snes";
        }
        g.title = g.sort_title = "Gra " + std::to_string(i);
        items.push_back(g);
        // „Las” tylko na PC, „Morze” na PC (1) i na SNES (3).
        groups->series.push_back({g.id, std::vector<std::string>{i < 2 ? "Las" : "Morze"}, {}, 0, false});
    }
    m.setItems(items);
    m.setGroups(groups);
    m.setFilter("grp:series");
    CHECK(m.count() == 2);
    m.setPlatform("fam:console");
    REQUIRE(m.count() == 1);
    CHECK(m.get(0).value("title").toString() == "Morze");
    CHECK(m.get(0).value("wide").toBool());
    REQUIRE(m.enter(0));
    CHECK(m.count() == 3);
    REQUIRE(m.leave() == 0);
    m.setPlatform("fam:arcade");
    CHECK(m.count() == 0);
}

TEST_CASE("Ukryte serie: wybrane, wszystkie i zadne", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items;
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (int i = 0; i < 8; ++i) {
        es::api::LibraryItem g;
        g.id = "gog:" + std::to_string(i);
        g.title = g.sort_title = "Gra " + std::to_string(i);
        items.push_back(g);
        // Seria złożona z dwóch węższych i dwie osobne; nazwa z przecinkiem i cudzysłowem.
        const std::string name = i < 2   ? "Kraina Las"
                                 : i < 4 ? "Kraina Morze"
                                 : i < 6 ? "Raz, \"dwa\""
                                         : "Zamek";
        groups->series.push_back({g.id, std::vector<std::string>{name},
                                  i < 4 ? std::vector<std::string>{"Kraina"} : std::vector<std::string>{}, 0,
                                  false});
    }
    m.setItems(items);
    m.setGroups(groups);
    m.setFilter("grp:series");
    const QStringList all{"Kraina", "Raz, \"dwa\"", "Zamek"};
    REQUIRE(m.count() == 3);
    CHECK(m.seriesNames() == all);

    m.setHiddenSeries(R"(["Kraina","Raz, \"dwa\""])");
    CHECK(m.count() == 1);
    CHECK(m.groupCount("grp:series") == 1);
    CHECK(m.seriesNames() == all);  // w ustawieniach zostają, żeby dało się je przywrócić
    m.setSearch("las");
    CHECK(m.count() == 0);  // szukanie nie odkrywa ukrytej serii
    m.setSearch("");

    m.setHiddenSeries("*");
    CHECK(m.count() == 0);
    CHECK(m.groupCount("grp:series") == 0);
    CHECK(m.seriesNames() == all);
    m.setHiddenSeries(R"(*["Zamek"])");  // tylko wybrane: seria, której nie ma na liście (nowa), jest ukryta
    CHECK(m.count() == 1);
    CHECK(m.groupCount("grp:series") == 1);
    m.setHiddenSeries("*");
    m.setFilter("");
    CHECK(m.count() == 8);  // gry zostają

    m.setFilter("grp:series");
    m.setHiddenSeries(R"(["Las"])");
    CHECK(m.count() == 3);  // nazwa spoza najwyższego poziomu niczego nie ukrywa
    m.setHiddenSeries("nie json");
    CHECK(m.count() == 3);
    m.setHiddenSeries("");
    CHECK(m.count() == 3);
}

TEST_CASE("Szukanie 8-11: gra wychodzi takze po tytule innego wydania", "[fast][client]") {
    es::api::LibraryItem g;
    g.id = "gog:1";
    g.title = "Gra";
    g.sort_title = "gra";
    LibraryModel m;
    m.setItems({g});
    m.setSearch("spiel");
    CHECK(m.count() == 0);
    m.setSearch("");
    m.setReleaseTitles({{"gog:1", "Das Spiel"}});
    m.setSearch("spiel");
    CHECK(m.count() == 1);
}

TEST_CASE("8-16: seria z dwoma markami to jedna zakladka Decka", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items;
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    const auto add = [&](const char* id, const char* system, const char* series,
                         std::vector<std::string> brands = {}) {
        es::api::LibraryItem g;
        g.id = id;
        g.title = g.sort_title = id;
        g.system_id = system;
        items.push_back(g);
        groups->series.push_back({id, std::vector<std::string>{series}, std::move(brands), 0, false});
    };
    for (const char* id : {"x1", "x2", "x3", "x4"}) {
        add(id, "snes", "Alfa Beta", {"Alfa", "Beta"});
    }
    add("a1", "nes", "Alfa");
    add("a2", "nes", "Alfa");
    add("b1", "nes", "Beta");
    add("b2", "nes", "Beta");
    m.setItems(items);
    m.setGroups(groups);
    m.setHidden({"sys:nes"});
    m.setFilter("grp:series");
    REQUIRE(m.count() == 2);  // obie marki zwinięte do tej samej serii
    const auto tabs = m.seriesWith({"x1", "x2", "x3", "x4"});
    REQUIRE(tabs.size() == 1);
    CHECK(tabs.front().name == "Alfa Beta");
    CHECK(tabs.front().games.size() == 4);
}

TEST_CASE("8-21: kategorie PC, konsole, komputery i arcade", "[fast][client]") {
    std::vector<es::api::LibraryItem> items;
    for (const char* system : {"", "psx", "snes", "amiga", "mame", "fbneo", "neogeo", "nieznany"}) {
        es::api::LibraryItem g;
        g.id = "g" + std::to_string(items.size());
        g.title = "Gra";
        g.source = *system == '\0' ? es::api::GameSource::gog : es::api::GameSource::emu;
        if (*system != '\0') {
            g.system_id = system;
        }
        items.push_back(std::move(g));
    }
    LibraryModel m;
    m.setItems(items);
    const auto games = [&](const char* key) {
        m.setFilter(key);
        return m.count();
    };
    CHECK(games("fam:pc") == 1);
    CHECK(games("fam:console") == 2);
    CHECK(games("fam:computer") == 1);
    CHECK(games("fam:arcade") == 3);

    es::ui::SourcesModel all;
    all.rebuild(items);
    CHECK(all.gamesAt(all.rowOf("fam:arcade")) == 3);
    CHECK(all.labelAt(all.rowOf("fam:computer")) == "Komputery");
    es::ui::SourcesModel some;
    some.rebuild(items, {"sys:mame", "sys:amiga"});  // ukryta platforma nie liczy się w kategorii
    CHECK(some.gamesAt(some.rowOf("fam:arcade")) == 2);
    CHECK(some.rowOf("fam:computer") == -1);
}

TEST_CASE("8-33: serie duzej biblioteki powstaja w tle, wygrywa ostatnia zmiana", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    std::vector<es::api::LibraryItem> items(3000);
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].id = "gog:" + std::to_string(i);
        items[i].title = items[i].sort_title = "Tytul " + std::to_string(i);
        items[i].year = i % 2 == 0 ? 1995 : 2005;
    }
    const auto groups = [](const char* series) {
        auto g = std::make_shared<es::ui::LibraryGroups>();
        for (const char* id : {"gog:1", "gog:2"}) {
            g->series.push_back({id, std::vector<std::string>{series}, {}, 0, false});
        }
        g->collections.push_back({"Wieczorem", "gog:3", true});
        return g;
    };
    int ready = 0;
    {
        LibraryModel m;
        QObject::connect(&m, &LibraryModel::grouped, [&] { ++ready; });
        m.setItems(items);
        m.setFilter("grp:series");
        m.setGroups(groups("Pierwsza"));
        CHECK(ready == 0);
        CHECK(m.groupCount("grp:collections") == 1);  // kolekcje bez czekania
        m.setGroups(groups("Druga"));
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (ready == 0 && std::chrono::steady_clock::now() < until) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        CHECK(ready == 1);
        CHECK(m.rowOf("grp:Druga") >= 0);
        CHECK(m.rowOf("grp:Pierwsza") < 0);
        // Otwarta kolekcja: gotowe drzewo serii nie zmienia jej filtrów na filtry całej biblioteki.
        m.setFilter("grp:collections");
        REQUIRE(m.enter(0));
        const auto one = m.facet("decade").size();
        m.setGroups(groups("Czwarta"));
        const auto later = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (ready == 1 && std::chrono::steady_clock::now() < later) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        CHECK(ready == 2);
        CHECK(m.facet("decade").size() == one);
        m.setGroups(groups("Trzecia"));
    }  // koniec modelu w trakcie liczenia
    CHECK(ready == 2);
}

TEST_CASE("Stan gry na okladce i liczba wszystkich gier", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items(3);
    for (int i = 0; i < 3; ++i) {
        items[static_cast<std::size_t>(i)].id = "gog:" + std::to_string(i);
        items[static_cast<std::size_t>(i)].title = std::string(1, static_cast<char>('A' + i));
    }
    m.setItems(std::move(items));
    int changes = 0;
    QObject::connect(&m, &LibraryModel::dataChanged, &m, [&] { ++changes; });
    m.setInstalled({QStringLiteral("gog:0")});
    m.setUnfinished({QStringLiteral("gog:0"), QStringLiteral("gog:1")});
    CHECK(changes == 2);
    const auto status = [&](int row) { return m.get(row).value(QStringLiteral("status")).toString(); };
    CHECK(status(0) == QStringLiteral("ready"));  // zainstalowana wygrywa z przerwaną aktualizacją
    CHECK(status(1) == QStringLiteral("paused"));
    CHECK(status(2).isEmpty());
    m.setSearch(QStringLiteral("zzz"));
    CHECK(m.count() == 0);
    CHECK(m.games() == 3);
}

TEST_CASE("Szczegoly bledu bez sekretow i nazwy konta", "[fast][client]") {
    using es::ui::redacted;
    const QString out = redacted(QStringLiteral(
        "C:\\Users\\Jan Nowak\\AppData\\x token=abc123 \"password\": \"tajne\" Authorization: Bearer qwe.rty "
        "esn-enroll:AAAA?x=1 https://x/?api_key=k1&b=2 "
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    for (const char* secret : {"Jan", "Nowak", "abc123", "tajne", "qwe", "AAAA", "k1", "0123456789"}) {
        INFO(secret);
        CHECK(!out.contains(QString::fromLatin1(secret)));
    }
    CHECK(out.contains(QStringLiteral("AppData")));
    es::ui::remember_problem(QStringLiteral("Brak"), QStringLiteral("kod 1"));
    CHECK(es::ui::problem_details(QStringLiteral("Brak")) == QStringLiteral("kod 1"));
    CHECK(es::ui::problem_details(QStringLiteral("Inny")).isEmpty());
}

TEST_CASE("8-54: wlasna kolejnosc gier w serii", "[fast][client]") {
    std::vector<es::api::LibraryItem> items;
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (int i = 1; i <= 4; ++i) {
        es::api::LibraryItem g;
        g.id = "gog:" + std::to_string(i);
        g.title = g.sort_title = "Saga " + std::to_string(i);
        items.push_back(g);
        groups->series.push_back({g.id, std::vector<std::string>{"Saga"}, {}, i * 1000, false});
    }
    es::ui::LibraryModel m;
    m.setItems(items);
    m.setGroups(groups);
    m.setFilter("grp:series");
    REQUIRE(m.enter(0));
    CHECK(m.shownIds() == QStringList{"gog:1", "gog:2", "gog:3", "gog:4"});
    CHECK(m.seriesPlace("gog:3").value("place").toInt() == 3);
    CHECK_FALSE(m.seriesPlace("gog:3").value("manual").toBool());

    // Trzecia przed drugą, potem przed pierwszą; pierwsza nie ma dokąd iść wcześniej.
    for (int n = 0; n < 3; ++n) {
        const QString next = m.movedInSeries("Saga", m.shownInSeries("gog:3"), "gog:3", -1);
        m.setSeriesOrder(next);
    }
    CHECK(m.shownIds() == QStringList{"gog:3", "gog:1", "gog:2", "gog:4"});
    CHECK(m.seriesPlace("gog:3").value("manual").toBool());

    // Tylko dwie gry widoczne (Deck): przeskok o widoczną, ukryte zostają na miejscu.
    const QString jumped = m.movedInSeries("Saga", {"gog:3", "gog:2"}, "gog:3", 1);
    m.setSeriesOrder(jumped);
    CHECK(m.shownIds() == QStringList{"gog:1", "gog:2", "gog:3", "gog:4"});

    // Nowa gra z dawną datą staje za ułożonymi; powrót do dat usuwa wpis.
    es::api::LibraryItem fresh = items.front();
    fresh.id = "gog:0";
    fresh.title = fresh.sort_title = "Saga 0";
    items.push_back(fresh);
    auto more = std::make_shared<es::ui::LibraryGroups>(*groups);
    more->series.push_back({fresh.id, std::vector<std::string>{"Saga"}, {}, 1, false});
    m.setItems(items);
    m.setGroups(more);
    CHECK(m.shownIds().back() == "gog:0");
    const QString dates = m.movedInSeries("Saga", {}, "gog:3", 0);
    CHECK(dates.isEmpty());
    m.setSeriesOrder(dates);
    CHECK(m.shownIds().front() == "gog:0");
}

TEST_CASE("8-89: logo platformy przy grze, bez logo przy serii", "[fast][client]") {
    LibraryModel m;
    std::vector<es::api::LibraryItem> items(4);
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].id = "gra:" + std::to_string(i);
        items[i].title = items[i].sort_title = "Gra " + std::to_string(i);
        items[i].source = i == 0 ? es::api::GameSource::gog : es::api::GameSource::emu;
        groups->series.push_back({items[i].id, std::vector<std::string>{"Las"}, {}, 0, false});
    }
    items[1].system_id = "snes";
    items[2].system_id = "psx";
    items[3].system_id = "nieznany";
    m.setItems(items);
    m.setGroups(groups);
    const auto logo = [&](int row) {
        return m.data(m.index(row), LibraryModel::PlatformLogoRole).toString();
    };
    CHECK(logo(1).isEmpty());
    m.setPlatformLogos({{"src:gog", "aa"}, {"sys:snes", "bb"}, {"sys:psx", "C:/loga/psx.svg"}});
    CHECK(logo(0) == "image://es/aa");
    CHECK(logo(1) == "image://es/bb");
    CHECK(logo(2) == "file:///C:/loga/psx.svg");
    CHECK(logo(3).isEmpty());  // widok pokazuje wtedy nazwę
    m.setFilter("grp:series");
    REQUIRE(m.count() == 1);
    CHECK(logo(0).isEmpty());
}
