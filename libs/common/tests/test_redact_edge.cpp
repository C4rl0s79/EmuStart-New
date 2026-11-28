// Redakcja (R2-06): granice (początek i koniec tekstu, sąsiednie pola), dane wieloliniowe, wiele sekretów
// w jednym wierszu, wielkość liter kluczy, wartości zakodowane procentowo, odporność na duże wejścia.

#include "es/common/redact.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

using es::common::kRedactedMarker;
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
    "a%2Fb%3Dc%2Bd-CANARY",
    "Zm9vYmFy-CANARY==",
    "CANARY.with.dots/and/slashes",
};

// Konteksty, w których sekret leży na brzegu: początek/koniec tekstu, po nawiasie, przecinku, średniku.
const std::vector<std::string_view> kBoundaryContexts = {
    "code=@S@",
    "?code=@S@",
    "code=@S@&",
    "&code=@S@",
    "(token=@S@)",
    "[token=@S@]",
    "token=@S@,",
    "token=@S@;",
    "token=@S@\n",
    "\ntoken=@S@",
    "\r\ntoken=@S@\r\n",
    "token=@S@ trailing words",
    "x=1&token=@S@&y=2",
    "password=@S@\nnext=line",
    "\"access_token\":\"@S@\"",
    "'refresh_token': '@S@'",
    "<a href=\"https://h.example.test/p?key=@S@\">",
    "CODE=@S@",
    "Access_Token=@S@",
    "AUTHORIZATION: Bearer @S@",
    "authorization:@S@",
    "cookie:sid=@S@",
    "Client-Secret=@S@",
    "API-KEY=@S@",
    "my_service_token=@S@",
    "db_password=@S@",
};

}  // namespace

TEST_CASE("redact: sekret na brzegach tekstu i pol", "[fast][redact][edge]") {
    for (const std::string_view canary : kCanaries) {
        for (const std::string_view ctx : kBoundaryContexts) {
            const std::string input = with_secret(ctx, canary);
            const std::string output = redact(input);
            INFO("wejscie: " << input);
            INFO("wyjscie: " << output);
            CHECK(output.find(canary) == std::string::npos);
            CHECK(output.find(kRedactedMarker) != std::string::npos);
            CHECK(redact(output) == output);
        }
    }
}

TEST_CASE("redact: jednoznakowy sekret znika (sprawdzenie przez znacznik)", "[fast][redact][edge]") {
    CHECK(redact("token=Q") == "token=" + std::string(kRedactedMarker));
    CHECK(redact("code=Q&state=1") == "code=" + std::string(kRedactedMarker) + "&state=1");
}

TEST_CASE("redact: wiele sekretow w jednym wierszu i w wielu wierszach", "[fast][redact][edge]") {
    const std::string one_line =
        redact("code=SECRET-A&token=SECRET-B&key=SECRET-C&user=bob&password=SECRET-D");
    for (const char* s : {"SECRET-A", "SECRET-B", "SECRET-C", "SECRET-D"}) {
        INFO(s);
        CHECK(one_line.find(s) == std::string::npos);
    }
    CHECK(one_line.find("user=bob") != std::string::npos);

    const std::string multi = redact(
        "start\n"
        "Authorization: Bearer SECRET-E\n"
        "mid=1\n"
        "Cookie: a=SECRET-F; b=SECRET-G\n"
        "{\n"
        "  \"user\": \"bob\",\n"
        "  \"client_secret\": \"SECRET-H\",\n"
        "  \"refresh_token\": \"SECRET-I\"\n"
        "}\n"
        "url=https://h.example.test/x?access_token=SECRET-J&ok=1\n"
        "end");
    for (const char* s : {"SECRET-E", "SECRET-F", "SECRET-G", "SECRET-H", "SECRET-I", "SECRET-J"}) {
        INFO(s);
        CHECK(multi.find(s) == std::string::npos);
    }
    CHECK(multi.starts_with("start\n"));
    CHECK(multi.ends_with("\nend"));
    CHECK(multi.find("mid=1\n") != std::string::npos);
    CHECK(multi.find("\"user\": \"bob\"") != std::string::npos);
    CHECK(multi.find("ok=1") != std::string::npos);
}

TEST_CASE("redact: konce wierszy LF i CRLF zachowane", "[fast][redact][edge]") {
    for (const std::string_view eol : {"\n", "\r\n"}) {
        const std::string e(eol);
        const std::string input = "a=1" + e + "Authorization: Bearer SECRET-Z" + e + "b=2" + e;
        const std::string out = redact(input);
        INFO(input);
        CHECK(out.find("SECRET-Z") == std::string::npos);
        CHECK(out.starts_with("a=1" + e));
        CHECK(out.ends_with("b=2" + e));
    }
}

// Bearer i Basic z tabulatorem zamiast spacji (naprawione po bramkach Etapu 2).
TEST_CASE("redact: Bearer z tabulatorem zamiast spacji", "[fast][redact][edge]") {
    const std::string out = redact("Bearer\tCANARY-TAB-TOKEN");
    CHECK(out.find("CANARY-TAB-TOKEN") == std::string::npos);
    const std::string basic = redact("Basic\tCANARY-TAB-TOKEN");
    CHECK(basic.find("CANARY-TAB-TOKEN") == std::string::npos);
}

TEST_CASE("redact: wartosc z bajtami nie-ASCII i niepoprawnym UTF-8", "[fast][redact][edge]") {
    const std::string out = redact("password=zażółć-SECRET\xC2\x85tail&x=1");
    CHECK(out.find("SECRET") == std::string::npos);
    CHECK(out.find("x=1") != std::string::npos);
    const std::string bad_utf8 = redact("token=SECRET\xFF\xFE end");
    CHECK(bad_utf8.find("SECRET") == std::string::npos);
}

TEST_CASE("redact: klucze tylko podobne do sekretnych zostaja", "[fast][redact][edge]") {
    for (const std::string_view text : {"codec=h264", "keyboard=us", "encode=utf8", "decode=1", "barcode=123",
                                        "passenger=3", "tokenizer=bpe", "secretary=anna", "monkeys=7"}) {
        INFO(std::string(text));
        CHECK(redact(text) == std::string(text));
    }
}

TEST_CASE("redact: duze i zlosliwe wejscia nie zawieszaja", "[fast][redact][edge]") {
    std::string repeated;
    for (int i = 0; i < 20000; ++i) {
        repeated += "token=";
    }
    CHECK_NOTHROW(redact(repeated));
    // Sztuczna wartość 2 mln znaków 'S' (test wydajności redakcji), nie prawdziwe hasło.
    const std::string huge_value = "password=" + std::string(2'000'000, 'S') + "&x=1";  // skipcq: SCT-A000
    const std::string out = redact(huge_value);
    CHECK(out.size() < 100);
    CHECK(out.find("x=1") != std::string::npos);
    std::string colons;
    std::string slashes;
    std::string bearers;
    for (int i = 0; i < 20000; ++i) {
        colons += "a:";
        slashes += "://";
        bearers += "Bearer ";
    }
    CHECK_NOTHROW(redact(colons));
    CHECK_NOTHROW(redact(slashes));
    CHECK_NOTHROW(redact(bearers));
}
