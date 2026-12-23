// 7-8: iiDB na odpowiedziach testowych (bez sieci i kluczy).
#include "es/cli/app/iidb_art.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

namespace app = es::cli::app;
namespace api = es::api;
namespace net = es::net;

TEST_CASE("7-8: iiDB - klucz w naglowku, pewne dopasowanie, strony, tylko pliki z jego serwera",
          "[fast][client]") {
    std::string last;
    std::string body;
    unsigned status = 200;
    const auto p = app::iidb_art(es::storage::SecretValue("tajny"),
                                 [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
                                     last = q.url;
                                     CHECK(q.url.starts_with("https://iidb-api.iisu.network/api/v1/"));
                                     CHECK(q.url.find("tajny") == std::string::npos);
                                     REQUIRE(q.headers.size() == 1);
                                     CHECK(q.headers[0].first == "X-API-Key");
                                     CHECK(q.headers[0].second == "tajny");
                                     net::Response res;
                                     res.result(status);
                                     res.set(boost::beast::http::field::retry_after, "7");
                                     res.body() = body;
                                     return res;
                                 });
    body = R"({"results":[{"parent_id":5,"name":"Doom","initial_release_year":1993},
        {"parent_id":6,"name":"Doom","initial_release_year":2016},{"parent_id":7,"name":"Doom II"},
        {"parent_id":"zly","name":"Doom"},3]})";
    CHECK(p.identify({"Doom (USA)", 1993, {}}).value() == "5");
    CHECK(last.ends_with("search/parents?q=Doom%20&limit=25"));
    CHECK_FALSE(p.identify({"Doom", std::nullopt, {}}).value());  // dwie gry, rok nieznany
    CHECK(p.search({"Doom", std::nullopt, {}}).value().size() == 3);

    body = R"({"items":[{"url":"https://assets.iisu.network/a/1.webp","resolution":"600x900",
        "thumbnail_url":"https://assets.iisu.network/a/1t.webp","mime_type":"image/webp"},
        {"url":"https://evil.example/2.png"},{"url":"https://assets.iisu.network/3.mp4","mime_type":"video/mp4"},
        {"url":"https://assets.iisu.network/4.png","resolution":"duzy"}],
        "page":{"next_cursor":"a+b/c","has_more":true}})";
    const auto page = p.art("5", {.kind = api::MediaKind::cover}).value();
    CHECK(last.ends_with("assets/parents/5/gallery?asset_type=boxart&animated=false&limit=50"));
    CHECK(page.more);
    REQUIRE(page.items.size() == 2);
    CHECK(page.items[0].w == 600);
    CHECK(page.items[0].h == 900);
    CHECK(page.items[0].thumb == "a/1t.webp");
    CHECK(app::art_url(p.provider, page.items[0].ref) == "https://assets.iisu.network/a/1.webp");
    CHECK(page.items[1].w == 0);
    body = R"({"items":[],"page":{"next_cursor":null}})";
    CHECK_FALSE(p.art("5", {.kind = api::MediaKind::cover, .page = 1}).value().more);
    CHECK(last.ends_with("&cursor=a%2Bb%2Fc"));
    last.clear();
    CHECK(p.art("5", {.kind = api::MediaKind::cover, .page = 2}).value().items.empty());
    CHECK(p.art("../5", {.kind = api::MediaKind::cover}).value().items.empty());
    CHECK(last.empty());  // nieznana strona i zły numer nie pytają serwisu

    status = 429;
    const auto limited = p.identify({"Doom", 1993, {}});
    REQUIRE_FALSE(limited);
    CHECK(limited.error().why == app::ArtFail::Why::limited);
    CHECK(limited.error().retry_after == std::chrono::seconds(7));
    status = 401;
    CHECK(p.identify({"Doom", 1993, {}}).error().why == app::ArtFail::Why::rejected);
    status = 403;
    CHECK(p.identify({"Doom", 1993, {}}).error().why == app::ArtFail::Why::unavailable);
    status = 200;
    body = "<html>";
    CHECK(p.identify({"Doom", 1993, {}}).error().why == app::ArtFail::Why::unavailable);
}
