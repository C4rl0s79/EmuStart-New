#include "server_fixture.hpp"

#include "es/cli/app/art_sources.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <string>

namespace app = es::cli::app;
namespace net = es::net;
using es::api::ArtProvider;
using es::storage::SecretStore;

TEST_CASE("7-4: klucz dostawcy zapisany dopiero po przyjeciu, inaczej zostaje poprzedni", "[fast][client]") {
    const es_cli_test::Dir t;
    const auto file = t.path / "keys.bin";
    auto keys = SecretStore::open(file).value();
    std::optional<unsigned> status = 200;
    int calls = 0;
    const app::ArtSend send = [&](const net::PublicRequest& r) -> net::NetResult<net::Response> {
        ++calls;
        CHECK(r.url.find("klucz") == std::string::npos);  // klucz nigdy w adresie
        REQUIRE(r.headers.size() == 1);
        CHECK(r.headers[0].second.starts_with("Bearer klucz-"));
        if (!status) {
            return std::unexpected(net::NetError{});
        }
        net::Response res;
        res.result(*status);
        return res;
    };
    const auto check = [&](std::string_view key) {
        return app::check_and_save_key(keys, ArtProvider::steamgriddb, key, send);
    };
    CHECK(check("klucz-1") == app::KeyCheck::saved);
    status = 401;
    CHECK(check("klucz-2") == app::KeyCheck::rejected);
    status = 429;
    CHECK(check("klucz-3") == app::KeyCheck::unavailable);
    status.reset();
    CHECK(check("klucz-4") == app::KeyCheck::unavailable);
    CHECK(calls == 4);
    CHECK(check("") == app::KeyCheck::malformed);
    CHECK(check("klucz-5\r\nX: y") == app::KeyCheck::malformed);
    CHECK(calls == 4);  // niepoprawny klucz nie wychodzi z komputera

    const auto name = app::art_key_name(ArtProvider::steamgriddb);
    CHECK(SecretStore::open(file).value().get(name).value().reveal() == "klucz-1");
}

TEST_CASE("7-4: kazdy dostawca ma strone klucza przez https", "[fast][client]") {
    REQUIRE_FALSE(app::art_sources().empty());
    for (const app::ArtSource& s : app::art_sources()) {
        INFO(s.label);
        CHECK(s.key_page.starts_with("https://"));
        CHECK(SecretStore::valid_name(app::art_key_name(s.provider)));
    }
}

TEST_CASE("7-7: klucz IGDB z dwoch czesci, zapisany dopiero po odpowiedzi IGDB", "[fast][client]") {
    const es_cli_test::Dir t;
    auto keys = SecretStore::open(t.path / "keys.bin").value();
    unsigned token_status = 200;
    unsigned api_status = 200;
    int calls = 0;
    const app::ArtSend send = [&](const net::PublicRequest& r) -> net::NetResult<net::Response> {
        ++calls;
        net::Response res;
        const bool token = r.url.starts_with("https://id.twitch.tv/");
        res.result(token ? token_status : api_status);
        res.body() = token ? R"({"access_token":"abc","expires_in":3600})" : "[]";
        return res;
    };
    const auto check = [&](std::string_view key) {
        return app::check_and_save_key(keys, ArtProvider::igdb, key, send);
    };
    for (const char* bad : {"samo-id", ":sekret", "id:", ""}) {
        CHECK(check(bad) == app::KeyCheck::malformed);
    }
    CHECK(calls == 0);
    token_status = 400;  // Twitch: zły identyfikator
    CHECK(check("id:sekret") == app::KeyCheck::rejected);
    token_status = 200;
    api_status = 500;
    CHECK(check("id:sekret") == app::KeyCheck::unavailable);
    CHECK_FALSE(keys.contains(app::art_key_name(ArtProvider::igdb)));
    api_status = 200;
    CHECK(check("id:sekret") == app::KeyCheck::saved);
    CHECK(keys.get(app::art_key_name(ArtProvider::igdb)).value().reveal() == "id:sekret");
}

TEST_CASE("7-10: TheGamesDB na zly klucz odpowiada 200 - klucz nie jest zapisywany", "[fast][client]") {
    const es_cli_test::Dir t;
    auto keys = SecretStore::open(t.path / "keys.bin").value();
    std::string body = R"({"remaining_monthly_allowance":0,"allowance_refresh_timer":0})";
    const app::ArtSend send = [&](const net::PublicRequest& r) -> net::NetResult<net::Response> {
        CHECK(r.url == "https://api.thegamesdb.net/v1/API/Limit?apikey=klucz%26x");
        net::Response res;
        res.result(200);
        res.body() = body;
        return res;
    };
    const auto check = [&] {
        return app::check_and_save_key(keys, ArtProvider::thegamesdb, "klucz&x", send);
    };
    CHECK(check() == app::KeyCheck::rejected);
    body = "<html>";
    CHECK(check() == app::KeyCheck::rejected);
    CHECK_FALSE(keys.contains(app::art_key_name(ArtProvider::thegamesdb)));
    body = R"({"remaining_monthly_allowance":0,"allowance_refresh_timer":3600})";  // dobry klucz, pula zużyta
    CHECK(check() == app::KeyCheck::saved);
}

TEST_CASE("8-53: pliki iiDB tylko z wlasnym, przyjetym kluczem", "[fast][client]") {
    const es_cli_test::Dir t;
    auto keys = SecretStore::open(t.path / "keys.bin").value();
    std::optional<unsigned> access = 200;
    int asked = 0;
    int fetched = 0;
    std::chrono::steady_clock::time_point now{};
    const auto files = [&](const SecretStore* store) {
        return app::art_files(
            store,
            [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
                ++asked;
                CHECK(q.url == "https://iidb-api.iisu.network/api/v1/me/access");
                if (!access) {
                    return std::unexpected(net::NetError{});
                }
                net::Response res;
                res.result(*access);
                return res;
            },
            [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
                ++fetched;
                CHECK(q.headers.empty());  // klucz nie trafia do serwera plików
                net::Response res;
                res.result(200);
                return res;
            },
            [&now] { return now; });
    };
    const auto get = [](const app::ArtSend& send, const char* url) {
        net::PublicRequest q;
        q.url = url;
        return send(q).value().result_int();
    };
    constexpr auto kFile = "https://assets.iisu.network/a.png";
    for (const SecretStore* store : {static_cast<const SecretStore*>(nullptr), &std::as_const(keys)}) {
        const auto none = files(store);
        CHECK(get(none, kFile) == 401);
        CHECK(get(none, "https://cdn2.steamgriddb.com/a.png") == 401);  // 8-65
        CHECK(get(none, "https://cdn.thegamesdb.net/images/a.png") == 401);
        CHECK(get(none, "https://images.igdb.com/a.png") == 200);
    }
    CHECK(asked == 0);
    CHECK(fetched == 2);

    REQUIRE(keys.set(app::art_key_name(ArtProvider::iidb), es::storage::SecretValue("klucz")));
    const auto own = files(&keys);
    CHECK(get(own, kFile) == 200);
    CHECK(get(own, kFile) == 200);
    CHECK(asked == 1);
    CHECK(fetched == 4);
    CHECK(get(own, "https://cdn2.steamgriddb.com/a.png") == 401);
    {
        auto more = SecretStore::open(t.path / "inne.bin").value();
        REQUIRE(more.set(app::art_key_name(ArtProvider::steamgriddb), es::storage::SecretValue("klucz")));
        const auto one = files(&more);
        CHECK(get(one, "https://cdn2.steamgriddb.com/a.png") == 200);
        CHECK(get(one, "https://cdn.thegamesdb.net/images/a.png") == 401);
        fetched = 4;
    }
    for (const std::optional<unsigned> bad :
         {std::optional(401U), std::optional(403U), std::optional(429U), std::optional<unsigned>()}) {
        now += std::chrono::minutes(11);
        access = bad;
        const int before = asked;
        CHECK(get(own, kFile) == 401);
        CHECK(get(own, kFile) == 401);
        CHECK(asked == before + 1);
    }
    CHECK(fetched == 4);
    now += std::chrono::minutes(2);
    access = 200;
    CHECK(get(own, kFile) == 200);
}
