// Redakcja sekretów w logach z „kanarkami” (THREAT-MODEL R2-06, T-45, T-83): znany sekret nie może pojawić
// się w wyjściu `redact`, niezależnie od kontekstu, w którym trafia do komunikatu.

#include "es/common/redact.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

using es::common::redact;

namespace {

std::string with_secret(std::string_view tmpl, std::string_view secret) {
    std::string out(tmpl);
    constexpr std::string_view kMark = "@S@";
    for (std::size_t pos = out.find(kMark); pos != std::string::npos; pos = out.find(kMark, pos)) {
        out.replace(pos, kMark.size(), secret);
        pos += secret.size();
    }
    return out;
}

const std::vector<std::string_view> kCanaries = {
    "CANARY-7f3a9c1e5b2d4a60",
    "kAnArY_Zq8Xw3Lp0Rt6Yv2Nm9",
    "c4n4ry.part1.part2-AbC123",
    "0123456789abcdef0123456789abcdef",
};

const std::vector<std::string_view> kContexts = {
    "GET /oauth/callback?code=@S@&state=xyz HTTP/1.1",
    "GET /v1/x?code=@S@",
    "https://api.example.test/path?token=@S@",
    "https://api.example.test/path?a=1&access_token=@S@&b=2",
    "refresh_token=@S@",
    "client_secret=@S@&grant_type=authorization_code",
    "https://cdn.example.test/file?key=@S@",
    "https://cdn.example.test/file?x=1&steamgriddb_api_key=@S@",
    "secure_link: https://cdn.example.test/a/b?signature=@S@&expires=1",
    "https://cdn.example.test/a?hdnea=@S@",
    "login=bob&password=@S@",
    "password=@S@",
    "Authorization: Bearer @S@",
    "authorization: Basic @S@",
    "Authorization: @S@",
    "Proxy-Authorization: @S@",
    "Cookie: sid=@S@; theme=dark",
    "Set-Cookie: session=@S@; Path=/; HttpOnly",
    "X-Api-Key: @S@",
    "{\"password\":\"@S@\"}",
    "{\"user\":\"bob\",\"access_token\": \"@S@\",\"x\":1}",
    "{'client_secret': '@S@'}",
    "{\"token\":@S@,\"x\":1}",
    "https://bob:@S@@host.example.test/path",
    "request failed: GET https://h.example.test/x?refresh_token=@S@: timeout",
    "std::runtime_error: bad token=@S@ (code 401)",
    "poll_secret=@S@",
    "device_token=@S@",
    "Bearer @S@",
    "line one\r\nAuthorization: Bearer @S@\r\nline three",
};

}  // namespace

TEST_CASE("redact: kanarek nie przechodzi w zadnym kontekscie", "[fast][redact]") {
    for (const std::string_view canary : kCanaries) {
        for (const std::string_view ctx : kContexts) {
            const std::string input = with_secret(ctx, canary);
            const std::string output = redact(input);
            INFO("wejście: " << input);
            INFO("wyjście: " << output);
            CHECK(output.find(canary) == std::string::npos);
            CHECK(output.find(es::common::kRedactedMarker) != std::string::npos);
            // Druga redakcja nic nie zmienia.
            CHECK(redact(output) == output);
        }
    }
}

TEST_CASE("redact: haslo ze spacjami jest ukryte w calosci", "[fast][redact]") {
    const std::string out = redact("password=hunter two CANARYWORD&user=bob");
    CHECK(out.find("hunter") == std::string::npos);
    CHECK(out.find("two") == std::string::npos);
    CHECK(out.find("CANARYWORD") == std::string::npos);
    CHECK(out.find("user=bob") != std::string::npos);  // pole po `&` zostaje
}

TEST_CASE("redact: tokeny esa_ i esd_ w dowolnym miejscu", "[fast][redact]") {
    const std::string access = "esa_" + std::string(43, 'A');
    const std::string device = "esd_" + std::string(43, 'b');
    const std::string out = redact("odrzucono " + access + " oraz " + device + " dla urządzenia 7");
    CHECK(out.find(access) == std::string::npos);
    CHECK(out.find(device) == std::string::npos);
    CHECK(out.find("dla urządzenia 7") != std::string::npos);
}

TEST_CASE("redact: zwykle komunikaty zostaja bez zmian", "[fast][redact]") {
    for (const std::string_view text : {
             "GET /api/v1/library?since=5&limit=100",
             "hello world",
             "error_code=404 status=failed",
             "monkey=banana turkey=yes",
             "Pobrano 12 chunków z 40 (code review: ok)",
             "Content-Type: application/json",
             "Host: 192.168.1.10:8443",
             "",
             "key without separator",
             "token",
             "token=",
         }) {
        INFO(std::string(text));
        CHECK(redact(text) == std::string(text));
    }
}

TEST_CASE("redact: zachowuje strukture wierszy i pola obok sekretu", "[fast][redact]") {
    const std::string input =
        "POST /api/v1/auth/token HTTP/1.1\r\n"
        "Host: srv.local\r\n"
        "Authorization: Bearer SECRETVALUE12345\r\n"
        "Content-Length: 20\r\n"
        "\r\n"
        "{\"user\":\"bob\",\"password\":\"SECRETVALUE12345\"}\n"
        "koniec";
    const std::string out = redact(input);
    CHECK(out.find("SECRETVALUE12345") == std::string::npos);
    CHECK(out.find("POST /api/v1/auth/token HTTP/1.1\r\n") == 0);
    CHECK(out.find("Host: srv.local\r\n") != std::string::npos);
    CHECK(out.find("Content-Length: 20\r\n\r\n") != std::string::npos);
    CHECK(out.find("\"user\":\"bob\"") != std::string::npos);
    CHECK(out.ends_with("\nkoniec"));
}

TEST_CASE("redact: nieprzerwany cudzyslow i skrajne wejscia nie zawieszaja ani nie crashuja",
          "[fast][redact]") {
    CHECK(redact("{\"password\":\"abc").find("abc") == std::string::npos);
    CHECK(redact("password=").find("password=") == 0);
    CHECK(redact("=").size() == 1);
    CHECK(redact(":").size() == 1);
    CHECK(redact("://").size() == 3);
    CHECK(redact("a://b:c@").find(":c@") == std::string::npos);
    CHECK_NOTHROW(redact(std::string(10000, 'x')));
    CHECK_NOTHROW(redact(std::string("\0\0\0", 3)));
}
