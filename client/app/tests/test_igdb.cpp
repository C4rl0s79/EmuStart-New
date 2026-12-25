// 7-7: token, zapytania i serie IGDB na odpowiedziach testowych (bez sieci i kluczy).
#include "es/cli/app/igdb.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <mutex>

using namespace es::cli;
namespace net = es::net;
namespace json = boost::json;

TEST_CASE("7-7: IGDB - sekret tylko w tresci do Twitcha, token raz, odswiezenie po 401", "[fast][client]") {
    int tokens = 0;
    int queries = 0;
    unsigned status = 200;
    const auto q = app::igdb(es::storage::SecretValue("moj-id:moj&sekret"),
                             [&](const net::PublicRequest& r) -> net::NetResult<net::Response> {
                                 CHECK(r.url.find("sekret") == std::string::npos);
                                 net::Response res;
                                 res.result(200);
                                 if (r.url == "https://id.twitch.tv/oauth2/token") {
                                     ++tokens;
                                     CHECK(r.body ==
                                           "client_id=moj-id&client_secret=moj%26sekret"
                                           "&grant_type=client_credentials");
                                     res.body() = R"({"access_token":"t)" + std::to_string(tokens) +
                                                  R"(","expires_in":5000})";
                                     return res;
                                 }
                                 CHECK(r.url == "https://api.igdb.com/v4/games");
                                 CHECK(r.body.find("sekret") == std::string::npos);
                                 REQUIRE(r.headers.size() == 2);
                                 CHECK(r.headers[0].second == "moj-id");
                                 ++queries;
                                 res.result(queries == 2 ? 401 : status);  // drugi raz token już nieważny
                                 res.body() = R"([{"id":1}])";
                                 return res;
                             });
    CHECK(q("games", "fields id;")->size() == 1);
    CHECK(tokens == 1);
    CHECK(q("games", "fields id;")->size() == 1);
    CHECK(tokens == 2);
    status = 429;
    CHECK(q("games", "fields id;").error().why == app::ArtFail::Why::limited);
    status = 403;
    CHECK(q("games", "fields id;").error().why == app::ArtFail::Why::rejected);
    status = 500;
    CHECK(q("games", "fields id;").error().why == app::ArtFail::Why::unavailable);
}

TEST_CASE("7-7c: serie - numer sklepu, platforma, poziomy, remake przy oryginale", "[fast][client]") {
    std::string fail_on;
    const app::IgdbQuery q = [&](std::string_view endpoint,
                                 const std::string& body) -> std::expected<json::array, app::ArtFail> {
        const auto has = [&](std::string_view s) { return body.find(s) != std::string::npos; };
        const auto rows = [](std::string_view s) { return json::parse(s).as_array(); };
        if (!fail_on.empty() && has(fail_on)) {
            return std::unexpected(app::ArtFail{});
        }
        if (endpoint == "external_games") {
            // Ten sam numer w innym sklepie (26) nie może podmienić gry.
            return rows(R"([{"uid":"100","game":900,"external_game_source":26},
                            {"uid":"100","game":10,"external_game_source":5}])");
        }
        if (endpoint == "collections") {
            return rows(
                R"([{"id":1,"name":"Szeroka","games":[1,2,3,10,11]},{"id":2,"name":"Yakuza","games":[10,11]},
                            {"id":3,"name":"Sama","games":[10]}])");
        }
        if (endpoint == "franchises") {
            return rows(R"([{"id":7,"name":"Ryu ga Gotoku"}])");
        }
        if (has("remakes = (")) {
            return rows(R"([{"id":12,"first_release_date":1000,"remakes":[10]}])");
        }
        if (has("where id = (10")) {
            return rows(R"([{"id":10,"name":"Yakuza Kiwami","first_release_date":5000,"collections":[1,2,3],
                             "franchises":[7]}])");
        }
        if (has("where id = (20)")) {
            return rows(R"([{"id":20,"first_release_date":300,"collections":[2]}])");
        }
        if (has("where name = (")) {
            CHECK(has("\"Judgment\""));
            CHECK(has("\"The Yakuza: Edycja\""));
            return rows(R"([{"id":30,"name":"Castlevania Judgment","platforms":[5],"collections":[1]},
                            {"id":31,"name":"Judgment","platforms":[6],"first_release_date":9,"collections":[1]},
                            {"id":32,"name":"Judgment","platforms":[8],"first_release_date":40,"collections":[2]},
                            {"id":33,"name":"Judgment","platforms":[8],"first_release_date":1,"game_type":5}])");
        }
        if (has("search \"The Yakuza Edycja\"")) {
            return rows(
                R"([{"id":21,"name":"The Yakuza: Edycja","first_release_date":800,"version_parent":20}])");
        }
        if (endpoint == "collection_relations") {
            // Zapętlone dane: Yakuza → Sega → Yakuza.
            return has("(1,2,3)")
                       ? rows(R"([{"child_collection":2,"parent_collection":{"id":8,"name":"Sega"}}])")
                       : rows(R"([{"child_collection":8,"parent_collection":{"id":2,"name":"Yakuza"}}])");
        }
        return json::array{};
    };
    const std::vector<app::SeriesGame> games{{"gog:100", "Inny tytul w sklepie", ""},
                                             {"emu:1", "Judgment (Europe)", "ps2"},
                                             {"emu:2", "Yakuza, The - Edycja (USA)", "psx"},
                                             {"emu:3", "Nieznana", "nes"}};
    const auto r = app::find_series(q, games);
    REQUIRE(r);
    REQUIRE(r->games.size() == 4);
    using Names = std::vector<std::string>;
    // „Szeroka” zawiera całą „Yakuzę”, więc jest nad nią; „Sama” ma jedną grę.
    CHECK(r->games[0].series == Names{"Yakuza", "Szeroka"});
    CHECK(r->games[0].groups == Names{"Ryu ga Gotoku"});
    CHECK(r->games[0].order == 1000);  // data oryginału, nie remake'u
    CHECK(r->parents == app::SeriesParents{{"Yakuza", {"Sega", "Szeroka"}}});
    CHECK(r->games[1].series == Names{"Yakuza"});
    CHECK(r->games[1].order == 40);
    CHECK(r->games[2].series == Names{"Yakuza"});  // z gry bazowej
    CHECK(r->games[2].order == 300);
    CHECK(r->games[3].series.empty());
    CHECK(r->games[3].id == "emu:3");

    // Awaria w dowolnym miejscu nie może wyglądać jak „gra bez serii”.
    for (const char* where : {"uid = (", "where name = (", "search \"Nieznana\"", "remakes = (",
                              "fields id,name,games", "child_collection = ("}) {
        fail_on = where;
        CHECK_FALSE(app::find_series(q, games));
    }
}

TEST_CASE("7-25: serie - tytul z dwiema nazwami szukany po kazdej z nich", "[fast][client]") {
    const app::IgdbQuery q = [](std::string_view endpoint,
                                const std::string& body) -> std::expected<json::array, app::ArtFail> {
        const auto has = [&](std::string_view s) { return body.find(s) != std::string::npos; };
        if (has("where name = (")) {
            CHECK((has("\"Pierwsza 2\"") && has("\"Druga: Cos\"")));
            return json::parse(R"([{"id":5,"name":"Druga: Cos","platforms":[52],"collections":[1]}])")
                .as_array();
        }
        if (has("search \"")) {
            return has("Inna") ? json::parse(R"([{"id":6,"name":"INNA","collections":[1]}])").as_array()
                               : json::array{};
        }
        return endpoint == "collections"
                   ? json::parse(R"([{"id":1,"name":"Seria","games":[5,6]}])").as_array()
                   : json::array{};
    };
    const std::vector<app::SeriesGame> games{{"emu:1", "Pierwsza 2 / Druga - Cos", "fbneo"},
                                             {"emu:2", "Nieznana / Inna", "fbneo"}};
    const auto r = app::find_series(q, games);
    REQUIRE(r);
    REQUIRE(r->games.size() == 2);
    CHECK(r->games[0].series == std::vector<std::string>{"Seria"});
    CHECK(r->games[1].series == std::vector<std::string>{"Seria"});
}

TEST_CASE("8-26: serie - podobny tytul, inne wydania i sam poczatek tytulu", "[fast][client]") {
    std::vector<std::string> asked;
    std::mutex lock;
    const app::IgdbQuery q = [&](std::string_view endpoint,
                                 const std::string& body) -> std::expected<json::array, app::ArtFail> {
        const auto has = [&](std::string_view s) { return body.find(s) != std::string::npos; };
        const auto rows = [](std::string_view s) { return json::parse(s).as_array(); };
        if (has("search \"")) {
            const std::scoped_lock held(lock);
            asked.push_back(body.substr(0, body.find(';')));
        }
        if (has("search \"Ganbare")) {
            return rows(
                R"([{"id":1,"name":"Ganbare Goemon 3: Shishi Juurokubee","platforms":[58],"collections":[1]},
                            {"id":2,"name":"Ganbare Goemon 2: Shishi Jurokubei","platforms":[58],"collections":[2]},
                            {"id":3,"name":"Ganbare Goemon 3: Shishi Jurokube","platforms":[6],"collections":[2]}])");
        }
        if (has("search \"Kraina\"")) {
            return rows(R"([{"id":4,"name":"Kraina: Droga do Domu","platforms":[8],"collections":[1]}])");
        }
        if (has("where name = (") && has("\"Tytul w USA\"")) {
            return rows(R"([{"id":5,"name":"Tytul w USA","platforms":[29],"collections":[1]}])");
        }
        return endpoint == "collections" ? rows(R"([{"id":1,"name":"Seria","games":[1,4,5]}])")
                                         : json::array{};
    };
    const std::vector<app::SeriesGame> games{
        {"emu:1", "Ganbare Goemon 3 - Shishi Jurokubei (Japan)", "snes", {}},
        {"emu:2", "Kraina - Drogha do Domu", "ps2", {}},
        {"emu:3", "Tytul w Europie", "megadrive", {"Tytul w USA"}},
        {"emu:4", "Ganbare Goemon 4 - Shishi Jurokubei", "snes", {}}};  // inna część
    const auto r = app::find_series(q, games);
    REQUIRE(r);
    using Names = std::vector<std::string>;
    CHECK(r->games[0].series == Names{"Seria"});
    CHECK(r->games[1].series == Names{"Seria"});
    CHECK(r->games[2].series == Names{"Seria"});
    CHECK(r->games[3].series.empty());
    CHECK(std::ranges::contains(asked, "search \"Kraina\""));
}

TEST_CASE("7-7: IGDB - okladki i tla, bez logo, animacji i zrzutow ekranu", "[fast][client]") {
    int asked = 0;
    const app::IgdbQuery q = [&](std::string_view endpoint,
                                 const std::string& body) -> std::expected<json::array, app::ArtFail> {
        ++asked;
        CHECK(endpoint != "screenshots");
        if (endpoint == "external_games") {
            return json::parse(R"([{"uid":"620","game":71,"external_game_source":1}])").as_array();
        }
        if (endpoint == "games" && body.find("where id = (71)") != std::string::npos) {
            return json::parse(R"([{"id":71,"name":"Portal 2"}])").as_array();
        }
        if (endpoint == "games") {
            return json::parse(R"([{"id":5,"name":"Doom","first_release_date":755395200},
                                   {"id":6,"name":"Doom","first_release_date":1463097600}])")
                .as_array();
        }
        return json::parse(R"([{"image_id":"co1abc","width":600,"height":800},{"image_id":""}])").as_array();
    };
    const auto p = app::igdb_art(q);
    CHECK(p.identify({"Inny tytul", {}, "620"}).value() == "71");
    CHECK(p.identify({"Doom (USA)", 1993, {}}).value() == "5");
    CHECK_FALSE(p.identify({"Doom", {}, {}}).value());

    using K = es::api::MediaKind;
    const auto cover = p.art("5", {K::cover, false, 0}).value();
    REQUIRE(cover.items.size() == 1);
    CHECK(cover.items[0].w == 600);
    CHECK_FALSE(cover.more);
    CHECK(app::art_url(p.provider, cover.items[0].ref) ==
          "https://images.igdb.com/igdb/image/upload/t_cover_big_2x/co1abc.jpg");
    CHECK(p.art("5", {K::hero, false, 0}).value().items[0].ref == "t_1080p/co1abc.jpg");

    asked = 0;
    CHECK(p.art("5", {K::logo, false, 0}).value().items.empty());
    CHECK(p.art("5", {K::cover, true, 0}).value().items.empty());
    CHECK(p.art("5; where id = 1", {K::cover, false, 0}).value().items.empty());  // tylko numer
    CHECK(asked == 0);
}

TEST_CASE("7-7c: dlugi lancuch serii jest ucinany", "[fast][client]") {
    app::SeriesParents up;
    app::SeriesParents down;
    for (int i = 0; i < 20'000; ++i) {
        app::add_parent(up, "s" + std::to_string(i + 1), "s" + std::to_string(i));
        app::add_parent(down, "s" + std::to_string(i), "s" + std::to_string(i + 1));
    }
    CHECK(up.contains("s32"));
    CHECK_FALSE(up.contains("s33"));  // tu łańcuch jest przecięty
    std::vector<std::string> names{"s1", "s19999"};
    app::drop_ancestors(names, {"s0"}, down);
    CHECK(names == std::vector<std::string>{"s19999"});
}
