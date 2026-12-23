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
