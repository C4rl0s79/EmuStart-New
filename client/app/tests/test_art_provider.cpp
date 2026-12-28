// 7-5: dopasowanie tytułów i zapytania do SteamGridDB na odpowiedziach testowych (bez sieci i kluczy).
#include "es/cli/app/art_provider.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <map>

using namespace es::cli;
namespace api = es::api;
namespace net = es::net;

TEST_CASE("7-5: klucz tytulu - tagi, przedimki, akcenty, liczby rzymskie", "[fast][client]") {
    using app::title_key;
    CHECK(title_key("Legend of Zelda, The - A Link to the Past (USA) [!]") ==
          title_key("The Legend of Zelda: A Link to the Past"));
    CHECK(title_key("Final Fantasy VII") == title_key("Final Fantasy 7"));
    CHECK(title_key("Final Fantasy VII") != title_key("Final Fantasy VIII"));
    CHECK(title_key("Pok\xC3\xA9mon Red") == title_key("Pokemon Red"));
    CHECK(title_key("Baldur\xE2\x80\x99s Gate II") == title_key("Baldur's Gate 2"));
    CHECK(title_key("Command & Conquer") == title_key("Command and Conquer"));
    CHECK(title_key("Mega Man X") != title_key("Mega Man 10"));
    CHECK_FALSE(title_key("\xD0\x96\xD1\x83\xD0\xBA").empty());  // cyrylica nie znika
    CHECK(title_key("(USA)").empty());
}

TEST_CASE("7-5: dopasowanie gry tylko pewne", "[fast][client]") {
    using app::pick_game;
    CHECK(pick_game({"Doom", 1993, {}}, {{"1", "Doom", 1993}, {"2", "Doom", 2016}}) == "1");
    CHECK_FALSE(pick_game({"Doom", std::nullopt, {}}, {{"1", "Doom", 1993}, {"2", "Doom", 2016}}));
    CHECK_FALSE(pick_game({"Doom", 1993, {}}, {{"3", "Doom II", 1994}}));  // podobny to nie ten sam
    CHECK_FALSE(pick_game({"Doom", 1993, {}}, {{"2", "Doom", 2016}}));
    CHECK(pick_game({"Doom", std::nullopt, {}}, {{"1", "Doom", 1993}, {"3", "Doom II", 1994}}) == "1");
    CHECK_FALSE(pick_game({"(USA)", std::nullopt, {}}, {{"1", "[!]", std::nullopt}}));
    // 7-32: kilka wpisów o tym samym tytule i rok wznowienia ze sklepu.
    CHECK(pick_game({"Doom", 1993, {}}, {{"1", "Doom", 1995}, {"2", "Doom", 1993}, {"3", "Doom", 1993}}) ==
          "2");
    CHECK(pick_game({"Doom", 1993, {}}, {{"1", "Doom", std::nullopt}, {"2", "Doom", 1994}}) == "2");
    const auto gog = app::art_game("gog:1", "Doom", 2012);
    CHECK(pick_game(gog, {{"1", "Doom", 1993}, {"2", "Doom", 2016}}) == "2");
    CHECK(pick_game(gog, {{"1", "Doom", 1993}}) == "1");
    CHECK_FALSE(pick_game(app::art_game("emu:snes:1", "Doom", 2012), {{"1", "Doom", 1993}}));
}

TEST_CASE("7-5: SteamGridDB - adresy, klucz w naglowku, tylko pliki z jego serwera, bledy",
          "[fast][client]") {
    std::map<std::string, std::string> answers;
    std::string last;
    unsigned status = 200;
    const auto sgdb = app::steamgriddb(es::storage::SecretValue("tajny"),
                                       [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
                                           last = q.url;
                                           CHECK(q.url.find("tajny") == std::string::npos);
                                           REQUIRE(q.headers.size() == 1);
                                           CHECK(q.headers[0].second == "Bearer tajny");
                                           net::Response res;
                                           res.result(status);
                                           res.set(boost::beast::http::field::retry_after, "120");
                                           for (const auto& [part, body] : answers) {
                                               if (q.url.find(part) != std::string::npos) {
                                                   res.body() = body;
                                               }
                                           }
                                           return res;
                                       });
    answers["search/"] = R"({"success":true,"data":[{"id":7,"name":"Doom II","release_date":780000000},
        {"id":5,"name":"DOOM","release_date":755395200},{"id":"zly"},3]})";
    CHECK(sgdb.identify({"Doom (USA)", 1993, {}}).value() == "5");
    CHECK(last == "https://www.steamgriddb.com/api/v2/search/autocomplete/Doom%20");
    answers["games/steam/2280"] = R"({"success":true,"data":{"id":9,"name":"Inny tytul"}})";
    CHECK(sgdb.identify({"Doom", 1993, "2280"}).value() == "9");

    answers["grids/game/5"] = R"({"success":true,"data":[{"url":"https://evil.example/a.png"},
        {"url":"https://cdn2.steamgriddb.com/grid/abc.png"},{"brak":1}]})";
    const auto page = sgdb.art("5", {.kind = api::MediaKind::cover}).value();
    CHECK_FALSE(page.more);
    REQUIRE(page.items.size() == 1);
    CHECK(page.items[0].ref == "grid/abc.png");
    CHECK(last.ends_with("types=static&nsfw=false&humor=false&limit=50&page=0"));
    answers["heroes/game/5"] =
        R"({"success":true,"total":120,"data":[{"url":"https://cdn2.steamgriddb.com/hero/a.webp","width":1920,
        "height":620,"thumb":"https://cdn2.steamgriddb.com/thumb/a.webm","author":{"name":"Ola"}},
        {"url":"https://cdn2.steamgriddb.com/hero/b.webp","thumb":"https://cdn2.steamgriddb.com/thumb/b.jpg"}]})";
    const auto heroes = sgdb.art("5", {.kind = api::MediaKind::hero, .animated = true, .page = 1}).value();
    CHECK(last.ends_with("types=animated&nsfw=false&humor=false&limit=50&page=1"));
    CHECK(heroes.more);
    REQUIRE(heroes.items.size() == 2);
    CHECK(heroes.items[0].w == 1920);
    CHECK(heroes.items[0].author == "Ola");
    CHECK(heroes.items[0].thumb.empty());  // film, nie obraz
    CHECK(heroes.items[1].thumb == "thumb/b.jpg");
    CHECK_FALSE(sgdb.art("5", {.kind = api::MediaKind::hero, .animated = true, .page = 2}).value().more);
    CHECK(app::art_url(api::ArtProvider::steamgriddb, page.items[0].ref) ==
          "https://cdn2.steamgriddb.com/grid/abc.png");
    CHECK_FALSE(app::art_url(api::ArtProvider::steamgriddb, "a@b/c").has_value());
    CHECK_FALSE(app::art_url(api::ArtProvider::steamgriddb, "a/../b.png").has_value());
    CHECK_FALSE(app::art_url(api::ArtProvider::steamgriddb, std::string(513, 'a')).has_value());
    CHECK_FALSE(app::art_url(api::ArtProvider::arcadedb, "a.png").has_value());

    answers["logos/game/5"] =
        R"({"success":true,"data":[{"url":"https://cdn2.steamgriddb.com/logo/a.png","language":"ja"},
        {"url":"https://cdn2.steamgriddb.com/logo/b.png","language":"zh-tw"},
        {"url":"https://cdn2.steamgriddb.com/logo/c.png","language":"en"},
        {"url":"https://cdn2.steamgriddb.com/logo/d.png"}]})";
    const auto logos = sgdb.art("5", {.kind = api::MediaKind::logo}).value().items;
    REQUIRE(logos.size() == 4);  // okno grafik pokazuje wszystkie
    CHECK_FALSE(logos[0].latin);
    CHECK_FALSE(logos[1].latin);
    CHECK(logos[2].latin);
    CHECK(logos[3].latin);
    answers.erase("logos/game/5");

    status = 404;
    CHECK(sgdb.art("5", {.kind = api::MediaKind::logo}).value().items.empty());
    using Why = app::ArtFail::Why;
    status = 401;
    CHECK(sgdb.art("5", {.kind = api::MediaKind::logo}).error().why == Why::rejected);
    status = 429;
    CHECK(sgdb.identify({"Doom", 1993, {}}).error().why == Why::limited);
    CHECK(sgdb.identify({"Doom", 1993, {}}).error().retry_after == std::chrono::seconds(120));
    status = 503;
    CHECK(sgdb.identify({"Doom", 1993, {}}).error().why == Why::unavailable);
    status = 200;
    answers["search/"] = "<html>";
    CHECK(sgdb.identify({"Doom", 1993, {}}).error().why == Why::unavailable);
}

TEST_CASE("7-7: okno grafik bierze najblizszy tytul, a zapytanie sie skraca", "[fast][client]") {
    using V = std::vector<std::string>;
    CHECK(app::search_phrases("Doom (USA)") == V{"Doom"});
    CHECK(app::search_phrases("007 - Spy Who Loved Me, The") ==
          V{"007 - Spy Who Loved Me", "Spy Who Loved Me", "007"});
    CHECK(app::search_phrases("Puzzle Bobble / Bust-A-Move").at(1) == "Puzzle Bobble");
    CHECK(app::search_phrases("").empty());
    // 7-25: dwie nazwy w tytule, początek tytułu bez numeru i podtytułu
    CHECK(app::title_names("A / B II / C") == V{"A / B II / C", "A", "B II", "C"});
    CHECK(app::title_names("AC/DC") == V{"AC/DC"});
    CHECK(app::title_names("a / b / c / d / e / f / g / h / i / j / k").size() == 9);
    CHECK(app::without_edition("A: The Definitive Edition") == "A");
    CHECK(app::without_edition("A B - Director's Cut") == "A B");
    CHECK(app::without_edition("A: B: 30th Anniversary Edition") == "A: B");
    CHECK(app::without_edition("A 2 Gold") == "A 2");
    CHECK(app::without_edition("A: Game of the Year Edition") == "A");
    CHECK(app::without_edition("Gold") == "Gold");
    CHECK(app::without_edition("Marigold") == "Marigold");
    CHECK(app::title_start("Mega Man X 2 - Cos (USA)") == "megamanx");
    CHECK(app::title_start("Gra II") == "gra");
    CHECK(app::title_start("Gra '98") == "gra");
    CHECK(app::title_start("1942") == "1942");
    app::ArtProviderClient p;
    int asked = 0;
    p.identify = [&](const app::ArtGame& g) -> std::expected<std::optional<std::string>, app::ArtFail> {
        ++asked;
        return g.title == "B" ? std::optional<std::string>("7") : std::nullopt;
    };
    CHECK(app::identify_game(p, {"A / B", 1990, {}}).value() == "7");
    CHECK(asked == 3);
    CHECK_FALSE(app::identify_game(p, {"A", 1990, {}}).value());
    CHECK(asked == 4);

    std::vector<app::ArtCandidate> found{{"1", "007 Racing", 2000},
                                         {"2", "Spy vs Spy", 1984},
                                         {"3", "The Spy Who Loved Me", 1990},
                                         {"4", "The Spy Who Loved Me", 1978}};
    app::rank_games({"007 - Spy Who Loved Me, The", 1990, {}}, found);
    CHECK(found[0].id == "3");  // rok rozstrzyga między takimi samymi tytułami
    CHECK(found[1].id == "4");
    found = {{"1", "Doom Eternal", {}}, {"2", "DOOM", {}}};
    app::rank_games({"Doom", {}, {}}, found);
    CHECK(found[0].id == "2");
}
