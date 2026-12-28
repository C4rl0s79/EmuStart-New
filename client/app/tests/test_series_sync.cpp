// 7-7c: Wikidata na odpowiedziach testowych i SeriesSync przeciw prawdziwemu es-server.
#include "server_fixture.hpp"

#include "es/cli/app/library_sync.hpp"
#include "es/cli/app/series_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/srv/infra/library_store.hpp"

#include <boost/json.hpp>

using namespace es::cli;
using namespace es_cli_test;
namespace srv = es::srv;
namespace json = boost::json;
using Names = std::vector<std::string>;

namespace {

constexpr std::int64_t kNow = 1'800'000'000'000;
constexpr std::int64_t kDay = 24LL * 3600 * 1000;

std::string sparql(const std::vector<std::map<std::string, std::string>>& rows) {
    json::array out;
    for (const auto& r : rows) {
        json::object o;
        for (const auto& [k, v] : r) {
            o[k] = json::object{{"type", "literal"}, {"value", v}};
        }
        out.push_back(std::move(o));
    }
    return json::serialize(json::object{{"results", json::object{{"bindings", std::move(out)}}}});
}

std::string wd(const std::string& id) {
    return "http://www.wikidata.org/" + std::string(id.starts_with("P") ? "prop/direct/" : "entity/") + id;
}

}  // namespace

TEST_CASE("7-7c: swiat i marka z Wikidaty, poziomy wyzej, petla, awaria", "[fast][client]") {
    const app::IgdbQuery igdb = [](std::string_view endpoint,
                                   const std::string& body) -> std::expected<json::array, app::ArtFail> {
        if (endpoint == "external_games") {
            return json::parse(R"([{"uid":"1","game":10,"external_game_source":5}])").as_array();
        }
        if (endpoint == "games" && body.find("where id = (10") != std::string::npos) {
            return json::parse(
                       R"([{"id":10,"slug":"baldurs-gate","name":"BG","collections":[1],"franchises":[7]}])")
                .as_array();
        }
        if (endpoint == "collections") {
            return json::parse(R"([{"id":1,"name":"Baldur's Gate","games":[10,11]}])").as_array();
        }
        if (endpoint == "franchises") {
            return json::parse(R"([{"id":7,"name":"Dungeons & Dragons"}])").as_array();
        }
        return json::array{};
    };
    int asked = 0;
    bool down = false;
    const app::ArtSend wiki = [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
        ++asked;
        CHECK(q.url == "https://query-next.wikidata.org/sparql");
        net::Response res;
        res.result(down ? 503 : 200);
        if (q.body.find("P5794") != std::string::npos || q.body.find("P1733") != std::string::npos) {
            const bool steam = q.body.find("P1733") != std::string::npos;
            const std::string i = wd(steam ? "P1733" : "P5794");
            const std::string k = steam ? "620" : "baldurs-gate";
            res.body() =
                sparql({{{"i", i}, {"k", k}, {"p", wd("P179")}, {"s", wd("Q1")}, {"n", "Seria z Wikidaty"}},
                        {{"i", i}, {"k", k}, {"p", wd("P1434")}, {"s", wd("Q2")}, {"n", "Forgotten Realms"}},
                        {{"i", i}, {"k", k}, {"p", wd("P8345")}, {"s", "zle\"id"}, {"n", "Odrzucone"}}});
        } else if (q.body.find("HAVING") != std::string::npos) {
            CHECK(q.body.find("Q4") != std::string::npos);
            res.body() = sparql({{{"s", wd("Q4")}}});
        } else {
            CHECK(q.body.find("zle") == std::string::npos);
            res.body() = sparql({{{"a", wd("Q2")}, {"s", wd("Q3")}, {"n", "Dungeons & Dragons universe"}},
                                 {{"a", wd("Q2")}, {"s", wd("Q4")}, {"n", "Wydawca universe"}},  // firma
                                 {{"a", wd("Q3")}, {"s", wd("Q2")}, {"n", "Forgotten Realms"}}});
        }
        return res;
    };
    const auto r = app::recognise_series(igdb, wiki, {{"gog:1", "BG", ""}});
    REQUIRE(r);
    CHECK_FALSE(r->partial);
    CHECK(r->games[0].series == Names{"Baldur's Gate"});     // seria z IGDB wygrywa
    CHECK(r->games[0].groups == Names{"Forgotten Realms"});  // D&D jest poziom wyżej
    CHECK(r->parents == app::SeriesParents{{"Forgotten Realms", {"Dungeons & Dragons"}}});

    const auto steam = app::recognise_series(nullptr, wiki, {{"steam:620", "Portal 2", ""}});
    REQUIRE(steam);
    CHECK(steam->games[0].series == Names{"Seria z Wikidaty"});

    down = true;
    const auto partial = app::recognise_series(igdb, wiki, {{"gog:1", "BG", ""}});
    REQUIRE(partial);
    CHECK(partial->partial);
    CHECK(partial->games[0].groups == Names{"Dungeons & Dragons"});

    asked = 0;
    CHECK(app::recognise_series(nullptr, wiki, {{"steam:1\") }", "Obca", ""}}));  // nie trafia do zapytania
    CHECK(asked == 0);
}

TEST_CASE("7-7c: serie na serwer i dla drugiego komputera, ponowienia", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    std::int64_t now = kNow;
    {
        es::db::Database sdb = open_server_db(f);
        srv::infra::LibraryStore lib(sdb);
        for (const auto& [title, id] :
             {std::pair{"Alfa", "1"}, std::pair{"Beta", "2"}, std::pair{"Gamma", "3"}}) {
            srv::domain::Game g;
            g.title = title;
            g.sort_title = title;
            REQUIRE(lib.save_game(g, id).has_value());
        }
    }
    const auto client = [&](const std::string& name) {
        auto db = infra::open_client_db(f.dir.path / name).value();
        infra::LibraryCache cache(db);
        REQUIRE(app::LibrarySync(session, cache).sync().has_value());
        return db;
    };
    const auto sync = [&](es::db::Database& db, bool igdb = true) {
        return app::SeriesSync(session, db, igdb, [&now] { return now; });
    };
    auto a = client("a.sqlite");
    CHECK_FALSE(sync(a, false).begin().value());  // bez klucza IGDB tylko gry Steam
    auto s = sync(a);
    REQUIRE(s.begin().value());
    REQUIRE(s.batch().size() == 3);
    app::SeriesFound found;
    found.games.resize(3);
    found.games[0] = {"gog:1", "alfa", "", {"Seria"}, {"Marka"}, 100};
    found.games[1].id = "gog:2";
    found.games[2] = {"gog:3", "", "", {"Seria"}, {}, 900'000'000'000};  // data spoza zakresu
    found.parents = {{"Seria", {"Wyżej"}}, {"Wyżej", {"Seria"}}};
    REQUIRE_OK(s.save(found));
    CHECK(s.batch().empty());

    // Drugi komputer dostaje wynik i o nic nie pyta; po 30 dniach wraca tylko gra bez serii.
    auto b = client("b.sqlite");
    CHECK_FALSE(sync(b).begin().value());
    CHECK(
        b.query_text("SELECT group_concat(target || series || grps || released, ' ') FROM series").value() ==
        a.query_text("SELECT group_concat(target || series || grps || released, ' ') FROM series").value());
    CHECK(b.query_text("SELECT series FROM series WHERE target = 'series:Seria'").value() == R"(["Wyżej"])");
    CHECK(b.query_text("SELECT count(*) FROM series WHERE target LIKE 'series:%'").value() == "1");
    CHECK(b.query_text("SELECT released FROM series WHERE target = 'gog:3'").value() == "0");
    now += 31 * kDay;
    auto later = sync(b);
    REQUIRE(later.begin().value());
    REQUIRE(later.batch().size() == 1);
    CHECK(later.position() == 2);  // 7-20: rozpoznane liczą się jako zrobione
    CHECK(later.total() == 3);
    CHECK(later.batch()[0].id == "gog:2");

    // Sama Wikidata nie odpowiada: znany wynik zostaje, gra wraca po dobie.
    found.games = {{"gog:2", "", "", {"Nowa"}, {}, 0}};
    found.parents.clear();
    found.partial = true;
    REQUIRE_OK(later.save(found));
    CHECK(b.query_text("SELECT series FROM series WHERE target = 'gog:2'").value() == "[]");
    CHECK_FALSE(sync(b).begin().value());
    now += 2 * kDay;
    auto last = sync(b);
    REQUIRE(last.begin().value());
    // Niepełny pusty wynik (Wikidata padła albo brak klucza) nie staje się „brakiem serii” dla innych.
    auto c = client("c.sqlite");
    auto unsure = sync(c);
    CHECK_FALSE(unsure.begin().value());
    REQUIRE(c.execute("DELETE FROM series WHERE target = 'gog:1'").has_value());
    app::SeriesFound none;
    none.games.resize(1);
    none.games[0].id = "gog:1";
    none.partial = true;
    REQUIRE_OK(unsure.save(none));
    CHECK(c.query_text("SELECT count(*) FROM series WHERE target = 'gog:1'").value() == "0");
    auto keyless = sync(b, false);
    none.partial = false;
    REQUIRE_OK(keyless.save(none));
    CHECK(b.query_text("SELECT series FROM series WHERE target = 'gog:1'").value() == R"(["Seria"])");

    CHECK(last.skip());  // awaria paczki nie zatrzymuje następnych, trzecia z rzędu tak
    CHECK(last.batch().empty());
    CHECK(last.skip());
    CHECK_FALSE(last.skip());
    REQUIRE(b.execute("DELETE FROM series_search WHERE game = 'gog:3'").has_value());
    auto order = sync(b);
    REQUIRE(order.begin().value());
    REQUIRE(order.batch().size() == 3);         // także gog:1, zapisana bez klucza
    CHECK(order.batch().back().id == "gog:2");  // nieudana na końcu
}

TEST_CASE("8-52: gra Steam szukana bez klucza IGDB jest pytana od razu, gdy klucz jest", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    std::int64_t now = kNow;
    const auto client = [&](const std::string& name) {
        auto db = infra::open_client_db(f.dir.path / name).value();
        es::api::LibraryItem game;
        game.id = "steam:7";
        game.source = es::api::GameSource::steam;
        game.title = game.sort_title = "Gra";
        REQUIRE(infra::LibraryCache(db).set_steam({game}).value());
        return db;
    };
    const auto sync = [&](es::db::Database& db, bool igdb) {
        return app::SeriesSync(session, db, igdb, [&now] { return now; });
    };
    auto a = client("a.sqlite");
    auto keyless = sync(a, false);
    REQUIRE(keyless.begin().value());
    app::SeriesFound found;
    found.games = {{"steam:7", "", "", {"Seria"}, {}, 0}};
    REQUIRE_OK(keyless.save(found));
    CHECK_FALSE(sync(a, false).begin().value());  // bez klucza dopiero za 30 dni
    auto keyed = sync(a, true);
    REQUIRE(keyed.begin().value());
    found.games[0].order = 571'449'600;
    REQUIRE_OK(keyed.save(found));
    CHECK(a.query_text("SELECT released FROM series WHERE target = 'steam:7'").value() == "571449600");
    CHECK_FALSE(sync(a, true).begin().value());
    now += 31 * kDay;
    CHECK_FALSE(sync(a, true).begin().value());
}

TEST_CASE("8-58: serie gier Steam z serwera, tylko dla pytajacego", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto db = infra::open_client_db(f.dir.path / "a.sqlite").value();
    std::vector<es::api::LibraryItem> games;
    for (const char* id : {"steam:7", "steam:8", "steam:9"}) {
        es::api::LibraryItem game;
        game.id = id;
        game.source = es::api::GameSource::steam;
        game.title = game.sort_title = std::string("Gra ") + id;
        games.push_back(game);
    }
    REQUIRE(infra::LibraryCache(db).set_steam(games).value());
    const auto sync = [&](bool igdb) { return app::SeriesSync(session, db, igdb, [] { return kNow; }); };
    auto first = sync(true);
    CHECK(first.begin().value());
    CHECK(first.batch().size() == 3);
    CHECK_FALSE(first.waiting());  // serwer bez klucza IGDB

    auto sdb = open_server_db(f);
    CHECK(sdb.query_text("SELECT group_concat(title, ', ') FROM igdb_titles").value() ==
          "Gra steam:7, Gra steam:8, Gra steam:9");
    // Wynik zadania serwera: seria, sama data i „brak serii”.
    REQUIRE(sdb.execute("INSERT INTO game_series(user_id, target, series, grps, released) VALUES"
                        "(0, 'steam:7', '[\"Seria\"]', '[\"Marka\"]', 100), (0, 'steam:8', '[]', '[]', 200),"
                        "(0, 'steam:9', '[]', '[]', 0)")
                .has_value());
    REQUIRE(db.execute("INSERT INTO series(target, manual, series, grps, released) VALUES"
                       "('steam:8', 0, '[\"Z Wikidaty\"]', '[]', 5), ('steam:9', 0, '[\"Znana\"]', '[]', 6)")
                .has_value());
    auto second = sync(true);
    REQUIRE(second.begin().value());
    CHECK(second.batch().size() == 2);  // rozpoznanej przez serwer klient już nie szuka
    const auto row = [&](const char* game) {
        auto s = db.prepare("SELECT series || grps || released FROM series WHERE target = ?1 AND manual = 0");
        REQUIRE((s && s->bind_text(1, game) && s->step().value()));
        return s->column_text(0);
    };
    CHECK(row("steam:7") == R"(["Seria"]["Marka"]100)");
    CHECK(row("steam:8") == R"(["Z Wikidaty"][]200)");
    CHECK(row("steam:9") == R"(["Znana"][]6)");

    // Same grupy z serwera nie kasują serii, a sama data nie blokuje serii znalezionej bez klucza.
    REQUIRE(sdb.execute("UPDATE game_series SET grps = '[\"Marka\"]' WHERE target = 'steam:9'").has_value());
    REQUIRE(db.execute("DELETE FROM series WHERE target = 'steam:8'").has_value());
    auto keyless = sync(false);
    REQUIRE(keyless.begin().value());
    CHECK(row("steam:9") == R"(["Znana"]["Marka"]6)");
    CHECK(row("steam:8") == "[][]200");
    app::SeriesFound found;
    found.games.resize(1);
    found.games[0] = {"steam:8", "", "", {"Z Wikidaty"}, {}, 0};
    REQUIRE_OK(keyless.save(found));
    CHECK(row("steam:8") == R"(["Z Wikidaty"][]200)");

    // Wspólna lista zmian nie zdradza gier Steam innych graczy.
    auto res =
        session.send(net::Request{boost::beast::http::verb::get, "/api/v1/me/series", {}, std::nullopt});
    REQUIRE(res);
    CHECK(res->body().find("steam:") == std::string::npos);
    // Zgłoszenie klienta nie zmienia wyniku serwera.
    const es::api::GameSeriesReport fake{{{"steam:7", Names{"Obca"}, {}, 1, false}}};
    REQUIRE(session.send(net::Request{boost::beast::http::verb::put, "/api/v1/me/series",
                                      es::api::to_json(fake), std::nullopt}));
    CHECK(sdb.query_text("SELECT series FROM game_series WHERE target = 'steam:7'").value() ==
          R"(["Seria"])");
}
