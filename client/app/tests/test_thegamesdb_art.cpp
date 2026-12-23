// 7-10: TheGamesDB na odpowiedziach testowych (bez sieci i kluczy).
#include "es/cli/app/thegamesdb_art.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace app = es::cli::app;
namespace api = es::api;
namespace net = es::net;

namespace {

struct Service {
    int left = 500;
    unsigned status = 200;
    std::vector<std::string> urls;

    net::NetResult<net::Response> operator()(const net::PublicRequest& q) {
        urls.push_back(q.url);
        CHECK(q.url.starts_with("https://api.thegamesdb.net/v1"));
        CHECK(q.url.ends_with("&apikey=ta%26jny") != q.url.ends_with("/Limit?apikey=ta%26jny"));
        std::string body = R"({"remaining_monthly_allowance":)";
        const bool limit = q.url.find("API/Limit") != std::string::npos;
        body += std::to_string(limit ? left : --left) + R"(,"extra_allowance":0,"data":)";
        if (q.url.find("ByGameName") != std::string::npos) {
            body += R"({"games":[{"id":53,"game_title":"Sonic the Hedgehog","release_date":"1991-06-23"},
                {"id":432,"game_title":"Sonic the Hedgehog 2","release_date":"1992-11-24"},{"id":"x"},4]})";
        } else if (!limit) {
            body += R"({"images":{"53":[
                {"type":"boxart","side":"back","filename":"boxart/back/53-1.jpg"},
                {"type":"boxart","side":"front","filename":"boxart/front/53-1.jpg","resolution":"1521x2156"},
                {"type":"screenshot","side":null,"filename":"screenshots/53-1.jpg"},
                {"type":"fanart","side":null,"filename":"fanart/53-1.jpg"}]}})";
        } else {
            body += "{}";
        }
        net::Response res;
        res.result(status);
        res.body() = body + "}";
        return res;
    }
};

}  // namespace

TEST_CASE("7-10: TheGamesDB - platforma, przod pudelka, jedno zapytanie o wszystkie rodzaje",
          "[fast][client]") {
    Service s;
    const auto p = app::thegamesdb_art(es::storage::SecretValue("ta&jny"), std::ref(s), 0);
    const auto sonic = app::art_game("emu:megadrive:0", "Sonic the Hedgehog (USA)", std::nullopt);
    CHECK(p.identify(sonic).value() == "53");
    REQUIRE(s.urls.size() == 1);
    CHECK(s.urls[0].find("filter%5Bplatform%5D=18&") != std::string::npos);
    const auto cover = p.art("53", {.kind = api::MediaKind::cover}).value();
    REQUIRE(cover.items.size() == 1);
    CHECK(cover.items[0].w == 1521);
    CHECK(app::art_url(p.provider, cover.items[0].ref) ==
          "https://cdn.thegamesdb.net/images/original/boxart/front/53-1.jpg");
    CHECK(p.art("53", {.kind = api::MediaKind::hero}).value().items.size() == 1);  // zrzut to nie tło
    CHECK(p.art("53", {.kind = api::MediaKind::logo}).value().items.empty());
    CHECK(s.urls.size() == 2);
    CHECK_FALSE(p.identify(app::art_game("emu:amigawhddemos:0", "Sonic the Hedgehog", std::nullopt)).value());
    CHECK(p.art("53&x=1", {.kind = api::MediaKind::cover}).value().items.empty());
    CHECK(s.urls.size() == 2);
    CHECK(p.identify(app::art_game("gog:1", "Sonic the Hedgehog", std::nullopt)).value() == "53");
    CHECK(s.urls.back().find("filter%5Bplatform%5D=1&") != std::string::npos);
}

TEST_CASE("7-10: TheGamesDB - automat zostawia rezerwe puli, wybor reczny z niej korzysta",
          "[fast][client]") {
    Service s;
    s.left = 102;
    const auto sonic = app::art_game("emu:megadrive:0", "Sonic the Hedgehog", std::nullopt);
    const auto p = app::thegamesdb_art(es::storage::SecretValue("ta&jny"), std::ref(s), 100);
    CHECK(p.identify(sonic).value() == "53");  // stan puli i jedno zapytanie
    CHECK(s.urls.size() == 2);
    CHECK(p.identify(sonic));
    REQUIRE_FALSE(p.identify(sonic));  // zostało 100
    CHECK(s.left == 100);
    const auto manual = app::thegamesdb_art(es::storage::SecretValue("ta&jny"), std::ref(s), 0);
    CHECK(manual.identify(sonic).value() == "53");
    s.status = 403;
    CHECK(manual.identify(sonic).error().why == app::ArtFail::Why::unavailable);
}
