#include "es/api/errors.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::api;

TEST_CASE("ErrorCode -> HTTP: tablica z docs/spec/enums.md", "[fast][errors]") {
    CHECK(http_status(ErrorCode::bad_request) == 400);
    for (const auto c : {ErrorCode::validation_failed, ErrorCode::unsupported_format,
                         ErrorCode::non_canonical, ErrorCode::invalid_path, ErrorCode::hash_mismatch}) {
        CHECK(http_status(c) == 422);
    }
    CHECK(http_status(ErrorCode::unauthorized) == 401);
    CHECK(http_status(ErrorCode::forbidden) == 403);
    CHECK(http_status(ErrorCode::not_found) == 404);
    CHECK(http_status(ErrorCode::chunk_not_in_version) == 404);
    CHECK(http_status(ErrorCode::conflict) == 409);
    CHECK(http_status(ErrorCode::gog_auth_required) == 409);
    CHECK(http_status(ErrorCode::version_gone) == 410);
    CHECK(http_status(ErrorCode::limit_exceeded) == 413);
    CHECK(http_status(ErrorCode::decompression_limit) == 413);
    CHECK(http_status(ErrorCode::rate_limited) == 429);
    CHECK(http_status(ErrorCode::internal) == 500);
    CHECK(http_status(ErrorCode::upstream_unavailable) == 502);
    CHECK(http_status(ErrorCode::insufficient_space) == 507);
}

TEST_CASE("Kazdy ErrorCode ma status HTTP 4xx lub 5xx", "[fast][errors]") {
    for (std::size_t i = 0; i < enum_count<ErrorCode>; ++i) {
        const int status = http_status(static_cast<ErrorCode>(i));
        INFO(to_string(static_cast<ErrorCode>(i)));
        CHECK(status >= 400);
        CHECK(status < 600);
    }
}

TEST_CASE("Stale API i kody zamkniecia WebSocket", "[fast][errors]") {
    CHECK(kApiVersion == 1);
    CHECK(kApiPrefix == "/api/v1");
    CHECK(ws_close::auth_timeout == 4000);
    CHECK(ws_close::unauthorized == 4001);
    CHECK(ws_close::device_revoked == 4004);
    CHECK(ws_close::heartbeat_timeout == 4008);
    CHECK(ws_close::slow_consumer == 4009);
    CHECK(ws_close::try_again_later == 1013);
}
