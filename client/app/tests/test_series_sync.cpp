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

namespace {

es::db::Database steam_client(const Fixture& f, const std::string& name,
                              const std::vector<std::string>& ids) {
    auto db = infra::open_client_db(f.dir.path / name).value();
    std::vector<es::api::LibraryItem> games;
    for (const std::string& id : ids) {
        es::api::LibraryItem game;
        game.id = id;
        game.source = es::api::GameSource::steam;
        game.title = game.sort_title = "Gra " + id;
        games.push_back(game);
    }
    REQUIRE(infra::LibraryCache(db).set_steam(games).value());
    return db;
}

}  // namespace

TEST_CASE("8-84: klient pyta sam tylko o gry Steam, reszte serii daje serwer", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    std::int64_t now = kNow;
    {
        es::db::Database sdb = open_server_db(f);
        srv::infra::LibraryStore lib(sdb);
        srv::domain::Game g;
        g.title = g.sort_title = "Alfa";
        REQUIRE(lib.save_game(g, "1").has_value());
    }
    auto db = steam_client(f, "a.sqlite", {"steam:7", "steam:8"});
    infra::LibraryCache cache(db);
    REQUIRE(app::LibrarySync(session, cache).sync().has_value());
    const auto sync = [&] { return app::SeriesSync(session, db, [&now] { return now; }); };
    const auto value = [&](es::db::Sql sql) { return db.query_text(sql).value(); };

    auto s = sync();
    REQUIRE(s.begin().value());
    REQUIRE(s.batch().size() == 2);  // bez „gog:1”
    app::SeriesFound found;
    found.games.resize(2);
    found.games[0] = {"steam:7", "gra", "", {"Seria"}, {"Marka"}, 100};
    found.games[1].id = "steam:8";
    found.parents = {{"Seria", {"Wyżej"}}, {"Wyżej", {"Seria"}}};
    REQUIRE_OK(s.save(found));
    CHECK(s.batch().empty());
    CHECK(value("SELECT series || grps || released FROM series WHERE target = 'steam:7'") ==
          R"(["Seria"]["Marka"]100)");
    CHECK(value("SELECT count(*) FROM series WHERE target = 'steam:8'") == "0");
    CHECK_FALSE(sync().begin().value());

    now += 31 * kDay;
    auto later = sync();
    REQUIRE(later.begin().value());
    // Wikidata nie odpowiada: znany wynik zostaje, gra wraca po dobie.
    found.games = {{"steam:7", "", "", {}, {}, 0}};
    found.parents.clear();
    found.partial = true;
    REQUIRE_OK(later.save(found));
    CHECK(value("SELECT series FROM series WHERE target = 'steam:7'") == R"(["Seria"])");
    now += 2 * kDay;
    auto last = sync();
    REQUIRE(last.begin().value());
    CHECK(last.batch().size() == 2);
    CHECK(last.skip());  // awaria paczki nie zatrzymuje następnych, trzecia z rzędu tak
    CHECK(last.batch().empty());
    CHECK(last.skip());
    CHECK_FALSE(last.skip());

    // Ujemny termin z wersji z kluczem IGDB znaczy to samo co dodatni.
    REQUIRE(db.execute("UPDATE series_search SET retry_at = -9000000000000").has_value());
    CHECK_FALSE(sync().begin().value());

    // Przycisk „Szukaj serii jeszcze raz”: pytanie o wszystko, znane serie zostają do nowej odpowiedzi.
    REQUIRE_OK(app::SeriesSync::forget_answers(db));
    CHECK(value("SELECT series FROM series WHERE target = 'steam:7'") == R"(["Seria"])");
    CHECK(value("SELECT count(*) FROM meta WHERE key = 'series_rev'") == "0");
    auto again = sync();
    REQUIRE(again.begin().value());
    CHECK(again.batch().size() == 2);
}

TEST_CASE("8-84: serie z serwera trafiaja na kazdy komputer i wracaja po ponownym szukaniu",
          "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto sdb = open_server_db(f);
    REQUIRE(sdb.execute("INSERT INTO game_series(user_id, target, series, grps, released) VALUES"
                        "(0, 'gog:1', '[\"Seria\"]', '[\"Marka\"]', 100),"
                        "(0, 'series:Seria', '[\"Wyzej\"]', '[]', 0)")
                .has_value());
    for (const char* name : {"a.sqlite", "b.sqlite"}) {
        auto db = infra::open_client_db(f.dir.path / name).value();
        const auto pull = [&] {
            CHECK_FALSE(
                app::SeriesSync(session, db, [] { return kNow; }).begin().value());  // nie ma o co pytać
            return db
                .query_text(
                    "SELECT group_concat(target || series || grps || released, ' ') FROM "
                    "(SELECT * FROM series WHERE manual = 0 ORDER BY target)")
                .value();
        };
        const std::string all = R"(gog:1["Seria"]["Marka"]100 series:Seria["Wyzej"][]0)";
        CHECK(pull() == all);
        REQUIRE(db.execute("DELETE FROM series").has_value());
        CHECK(pull() != all);  // zwykłe pytanie tylko o zmiany
        REQUIRE_OK(app::SeriesSync::forget_answers(db));
        CHECK(pull() == all);
    }
}

TEST_CASE("8-58: serie gier Steam z serwera, tylko dla pytajacego", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto db = steam_client(f, "a.sqlite", {"steam:7", "steam:8", "steam:9"});
    const auto sync = [&] { return app::SeriesSync(session, db, [] { return kNow; }); };
    auto first = sync();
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
    auto second = sync();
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

    // Same grupy z serwera nie kasują serii, a sama data nie blokuje serii znalezionej w Wikidacie.
    REQUIRE(sdb.execute("UPDATE game_series SET grps = '[\"Marka\"]' WHERE target = 'steam:9'").has_value());
    REQUIRE(db.execute("DELETE FROM series WHERE target = 'steam:8'").has_value());
    auto third = sync();
    REQUIRE(third.begin().value());
    CHECK(row("steam:9") == R"(["Znana"]["Marka"]6)");
    CHECK(row("steam:8") == "[][]200");
    app::SeriesFound found;
    found.games.resize(1);
    found.games[0] = {"steam:8", "", "", {"Z Wikidaty"}, {}, 0};
    REQUIRE_OK(third.save(found));
    CHECK(row("steam:8") == R"(["Z Wikidaty"][]200)");

    // 8-105: pełna synchronizacja nie kasuje serii wybranej przez gracza dla gry Steam.
    REQUIRE(db.execute("INSERT INTO series(target, manual, series, grps, released, pending) VALUES"
                       "('steam:7', 1, '[\"Moja\"]', '[]', 0, 0), ('gog:77', 1, '[\"Obca\"]', '[]', 0, 0)")
                .has_value());
    REQUIRE(db.execute("INSERT INTO meta(key, value) VALUES('series_full', '1')").has_value());
    auto fourth = sync();
    REQUIRE(fourth.begin().has_value());
    CHECK(db.query_text("SELECT group_concat(target) FROM series WHERE manual = 1").value() ==
          std::optional<std::string>("steam:7"));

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
