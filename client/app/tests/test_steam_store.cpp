#include "server_fixture.hpp"

#include "es/cli/app/steam_store.hpp"
#include "es/cli/infra/client_db.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace app = es::cli::app;
namespace api = es::api;
namespace net = es::net;

namespace {

app::ArtSend answer(std::string body, unsigned status = 200, std::string* asked = nullptr) {
    return [=](const net::PublicRequest& q) -> net::NetResult<net::Response> {
        if (asked != nullptr) {
            *asked = q.url;
        }
        net::Response r;
        r.result(status);
        r.body() = body;
        return r;
    };
}

}  // namespace

TEST_CASE("8-52: data ze sklepu Steam", "[fast][client]") {
    CHECK(app::steam_date("10 października 2007") == "2007-10-10");
    CHECK(app::steam_date("1 maja 2020") == "2020-05-01");
    CHECK(app::steam_date("3 marca 1999") == "1999-03-03");
    for (const char* bad : {"", "Wkrótce", "2025", "Q4 2025", "0 maja 2020", "32 maja 2020", "5 maja 20x0",
                            "5 May, 2020", "5  2020"}) {
        CAPTURE(bad);
        CHECK_FALSE(app::steam_date(bad).has_value());
    }
}

TEST_CASE("8-52: opis gry Steam jest zwyklym tekstem, a zle pole nie zabiera reszty", "[fast][client]") {
    std::string asked;
    const std::string body = R"({"620":{"success":true,"data":{
        "about_the_game":"<p>Pierwszy <b>akapit</b></p><script>zle()</script><img src=\"https://x/y.png\">",
        "short_description":"Krotki","developers":["Studio","Drugie"],"publishers":[7],
        "genres":[{"id":"1","description":"Akcja"},{"id":"2","description":"Akcja"}],
        "release_date":{"coming_soon":false,"date":"19 kwietnia 2011"}}}})";
    const auto got = app::fetch_steam_details("steam:620", "Gra", answer(body, 200, &asked));
    REQUIRE((got && *got));
    const api::GameDetails& d = **got;
    CHECK(asked == "https://store.steampowered.com/api/appdetails?appids=620&l=polish");
    REQUIRE(d.description.has_value());
    REQUIRE(d.description->blocks.size() == 1);
    CHECK(d.description->source == api::DescriptionSource::steam);
    CHECK(api::to_json(d).find("zle()") == std::string::npos);
    CHECK(api::to_json(d).find("https://") == std::string::npos);
    REQUIRE(d.meta.has_value());
    CHECK(d.meta->developer == "Studio, Drugie");
    CHECK_FALSE(d.meta->publisher.has_value());
    CHECK(d.meta->genres == std::vector<std::string>{"Akcja"});
    CHECK(d.meta->release_date == "2011-04-19");
    CHECK(d.year == 2011);
}

TEST_CASE("8-52: opis z samych filmikow ustepuje krotkiemu", "[fast][client]") {
    const auto got = app::fetch_steam_details("steam:5", "Gra", answer(R"({"5":{"success":true,"data":{
        "about_the_game":"<p><video><source src='https://x/y.webm'></video></p>",
        "short_description":"Krotki"}}})"));
    REQUIRE((got && *got && (*got)->description));
    CHECK((*got)->description->blocks.front().spans.front().t == "Krotki");
}

TEST_CASE("8-52: sklep bez gry, limit i smieci", "[fast][client]") {
    const auto none = app::fetch_steam_details("steam:5", "Gra", answer(R"({"5":{"success":false}})"));
    REQUIRE(none.has_value());
    CHECK_FALSE(none->has_value());
    CHECK(app::fetch_steam_details("steam:5", "Gra", answer("", 429)).error().why ==
          app::ArtFail::Why::limited);
    for (const char* body : {"null", "", "[]", "<html>", R"({"6":{"success":true}})", R"({"5":[]})"}) {
        CAPTURE(body);
        CHECK_FALSE(app::fetch_steam_details("steam:5", "Gra", answer(body)).has_value());
    }
    std::string asked;
    CHECK_FALSE(app::fetch_steam_details("gog:5", "Gra", answer("null", 200, &asked)).value().has_value());
    CHECK(asked.empty());
}

TEST_CASE("8-52: dane sklepu zostaja w bazie i daja grze rok", "[fast][client]") {
    const es_cli_test::Dir t;
    auto db = es::cli::infra::open_client_db(t.path / "client.sqlite").value();
    es::cli::infra::LibraryCache cache(db);
    api::LibraryItem game;
    game.id = "steam:620";
    game.source = api::GameSource::steam;
    game.title = game.sort_title = "Gra";
    REQUIRE(cache.set_steam({game}).value());
    CHECK_FALSE(app::steam_store_entry(db, game.id).has_value());

    auto got = app::fetch_steam_details(
        game.id, "Gra",
        answer(R"({"620":{"success":true,"data":{"release_date":{"date":"19 kwietnia 2011"}}}})"));
    REQUIRE((got && *got));
    REQUIRE(app::save_steam_store(db, game.id, {.fetched_at = 7, .details = *got}));
    const auto known = app::steam_store_entry(db, game.id);
    REQUIRE((known && known->details));
    CHECK(known->fetched_at == 7);
    CHECK(known->details->year == 2011);
    CHECK(cache.find(game.id).value()->year == 2011);

    api::LibraryItem other = game;
    other.id = "steam:7";
    REQUIRE(cache.set_steam({game, other}).value());  // lista pisana od nowa: rok zostaje
    CHECK(cache.find(game.id).value()->year == 2011);
    CHECK_FALSE(cache.find(other.id).value()->year.has_value());

    // 8-77: najpierw niepytana, potem najstarsza; świeżych nie pytamy.
    CHECK(app::next_steam_store(db, app::kSteamStoreFresh) == other.id);
    REQUIRE(app::save_steam_store(db, other.id, {.fetched_at = 8, .details = std::nullopt}));
    CHECK_FALSE(app::next_steam_store(db, app::kSteamStoreFresh + 6).has_value());
    CHECK(app::next_steam_store(db, app::kSteamStoreFresh + 8) == game.id);
    REQUIRE(app::steam_store_entry(db, other.id).has_value());
    CHECK_FALSE(app::steam_store_entry(db, other.id)->details.has_value());
}
