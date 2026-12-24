// Kafelek serii (8-6): skąd bierze się logo i ilustracja.
#include "es/ui/library_model.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

using es::ui::LibraryModel;

TEST_CASE("Kafelek serii: logo gry o nazwie serii, ilustracja z paczki albo wedlug gatunku",
          "[fast][client]") {
    const auto item = [](const char* id, const char* title, std::vector<std::string> genres) {
        es::api::LibraryItem g;
        g.id = id;
        g.title = title;
        g.sort_title = title;
        g.genres = std::move(genres);
        return g;
    };
    LibraryModel m;
    m.setItems({item("gog:1", "The Saga: Powrót", {"Racing"}), item("gog:2", "Saga", {"Racing"}),
                item("gog:3", "Sagarmatha", {"Puzzle"}), item("gog:4", "Inna gra", {}),
                item("gog:5", "Jeszcze inna", {})});
    auto groups = std::make_shared<es::ui::LibraryGroups>();
    for (const char* id : {"gog:1", "gog:2", "gog:3"}) {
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
    CHECK(logo("Saga") == "image://es/" + QString::fromStdString(a));  // bez „The”
    m.setArt({}, {{"gog:3", c}});
    CHECK(logo("Saga").isEmpty());  // „Sagarmatha” to inne słowo

    const auto saga = m.get(m.rowOf("grp:Saga"));
    CHECK(saga.value("wide").toBool());
    CHECK(saga.value("cover").toString() == "qrc:/emustart/series/racing.jpg");
    CHECK(m.get(m.rowOf("grp:Obca")).value("cover").toString() == "qrc:/emustart/series/action.jpg");
    m.setSeriesArt({{"Saga", a}});
    CHECK(m.get(m.rowOf("grp:Saga")).value("cover").toString() == "image://es/" + QString::fromStdString(a));
}
