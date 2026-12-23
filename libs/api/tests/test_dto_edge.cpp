#include "es/api/dto.hpp"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <string>
#include <string_view>

using namespace es::api;

namespace {

const std::string kTail(43, 'A');

// Testowe hasło z fikstury, nie dane logowania.
std::string enroll_json(std::string_view login = "jan",
                        std::string_view password = "bardzo-dlugie-haslo",  // skipcq: SCT-A000
                        std::string_view name = "Laptop", std::string_view extra = {}) {
    std::string out = R"({"login":")" + std::string(login) + R"(","password":")" + std::string(password) +
                      R"(","device_name":")" + std::string(name) + "\"";
    if (!extra.empty()) {
        out += ",";
        out += extra;
    }
    return out + "}";
}

void expect_error(const ParseResult<EnrollRequest>& r, ErrorCode code, std::string_view pointer = {}) {
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == code);
    if (!pointer.empty()) {
        CHECK(r.error().pointer == pointer);
    }
}

}  // namespace

TEST_CASE("DTO ostre: poprawne minimalne zadanie przechodzi", "[fast][dto][strict]") {
    CHECK(parse_enroll_request(enroll_json()).has_value());
}

TEST_CASE("DTO ostre: nieznane pole to validation_failed ze wskazaniem pola", "[fast][dto][strict]") {
    expect_error(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "Laptop", R"("admin":true)")),
                 ErrorCode::validation_failed, "/admin");
    expect_error(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "Laptop", R"("a/b":1)")),
                 ErrorCode::validation_failed, "/a~1b");
}

TEST_CASE("DTO ostre: nieznane pole w obiekcie zagniezdzonym", "[fast][dto][strict]") {
    const std::string body =
        R"({"items":[{"id":1,"name":"a","state":"active","created_at":5,"current":false,"x":1}]})";
    const auto r = parse_device_list(body);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::validation_failed);
    CHECK(r.error().pointer == "/items/0/x");
}

TEST_CASE("DTO ostre: brak pola wymaganego", "[fast][dto][strict]") {
    expect_error(parse_enroll_request(R"({"login":"jan","password":"bardzo-dlugie-haslo"})"),
                 ErrorCode::validation_failed, "/device_name");
    expect_error(parse_enroll_request("{}"), ErrorCode::validation_failed, "/login");
}

TEST_CASE("DTO ostre: sam kod bez loginu i hasla, ale nie z jednym z nich", "[fast][dto][strict]") {
    const auto only = parse_enroll_request(R"({"device_name":"x","enroll_code":"ABCDEFGHJKMNP"})");
    REQUIRE(only.has_value());
    CHECK((only->login.empty() && only->password.empty()));
    CHECK(parse_enroll_request(to_json(*only)).value() == *only);
    expect_error(parse_enroll_request(R"({"login":"jan","device_name":"x","enroll_code":"ABCDEFGHJKMNP"})"),
                 ErrorCode::validation_failed, "/password");
    expect_error(parse_enroll_request(
                     R"({"password":"bardzo-dlugie-haslo","device_name":"x","enroll_code":"ABCDEFGHJKMNP"})"),
                 ErrorCode::validation_failed, "/login");
}

TEST_CASE("DTO ostre: zle typy pol", "[fast][dto][strict]") {
    expect_error(parse_enroll_request(R"({"login":5,"password":"bardzo-dlugie-haslo","device_name":"x"})"),
                 ErrorCode::validation_failed, "/login");
    expect_error(parse_enroll_request(R"({"login":null,"password":"bardzo-dlugie-haslo","device_name":"x"})"),
                 ErrorCode::validation_failed, "/login");
    CHECK_FALSE(parse_enroll_decision(R"({"allow":"true"})").has_value());
    CHECK_FALSE(parse_enroll_decision(R"({"allow":1})").has_value());
    CHECK_FALSE(parse_enroll_decision(R"({"allow":null})").has_value());
}

TEST_CASE("DTO ostre: korzen nie jest obiektem", "[fast][dto][strict]") {
    for (const char* body : {"[]", "5", "\"a\"", "true", "null"}) {
        INFO(body);
        const auto r = parse_enroll_decision(body);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::validation_failed);
    }
}

TEST_CASE("DTO ostre: niepoprawny JSON i pusta tresc to bad_request", "[fast][dto][strict]") {
    for (const char* body :
         {"", "{", "{\"allow\":true", "{\"allow\":true}}", "{\"allow\":true} x", "{allow:true}",
          "{\"allow\":true,}", "{/*c*/\"allow\":true}", "\xEF\xBB\xBF{\"allow\":true}"}) {
        INFO(body);
        const auto r = parse_enroll_decision(body);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::bad_request);
    }
}

TEST_CASE("DTO ostre: niepoprawny UTF-8 to bad_request", "[fast][dto][strict]") {
    const std::string body =
        std::string(R"({"login":"jan","password":"bardzo-dlugie-haslo","device_name":")") + "\xC3\x28" +
        "\"}";
    expect_error(parse_enroll_request(body), ErrorCode::bad_request);
}

TEST_CASE("DTO ostre: powtorzony klucz jest odrzucony takze gdy zapisany ucieczka", "[fast][dto][strict]") {
    const auto r1 = parse_enroll_decision(R"({"allow":true,"allow":false})");
    REQUIRE_FALSE(r1.has_value());
    CHECK(r1.error().code == ErrorCode::validation_failed);
    const auto r2 = parse_enroll_decision(R"({"allow":true,"allow":false})");
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().code == ErrorCode::validation_failed);
    // Ten sam klucz w roznych obiektach jest dozwolony.
    const std::string two =
        R"({"items":[{"id":1,"name":"a","state":"active","created_at":5,"current":false},)"
        R"({"id":2,"name":"b","state":"active","created_at":5,"current":true}]})";
    CHECK(parse_device_list(two).has_value());
}

TEST_CASE("DTO ostre: zbyt gleboko zagniezdzony JSON to limit_exceeded", "[fast][dto][strict]") {
    std::string body = "{\"allow\":";
    for (int i = 0; i < 40; ++i) {
        body += "[";
    }
    for (int i = 0; i < 40; ++i) {
        body += "]";
    }
    body += "}";
    const auto r = parse_enroll_decision(body);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::limit_exceeded);
}

TEST_CASE("DTO limity: tresc ponad limit trasy to limit_exceeded przed parsowaniem", "[fast][dto][limits]") {
    // enrollDevice: 4096 B. Treść jest niepoprawnym JSON-em, a mimo to kod to 413, nie 400.
    const std::string over(4097, 'x');
    expect_error(parse_enroll_request(over), ErrorCode::limit_exceeded);
    // Dokładnie na limicie: parsowana (i odrzucona jako zły JSON, nie jako za duża).
    const std::string at(4096, 'x');
    expect_error(parse_enroll_request(at), ErrorCode::bad_request);

    CHECK(parse_enroll_poll_request(std::string(1025, ' ')).error().code == ErrorCode::limit_exceeded);
    CHECK(parse_token_request(std::string(1025, ' ')).error().code == ErrorCode::limit_exceeded);
    CHECK(parse_enroll_decision(std::string(257, ' ')).error().code == ErrorCode::limit_exceeded);
    CHECK(parse_enroll_decision(std::string(256, ' ')).error().code == ErrorCode::bad_request);
}

TEST_CASE("DTO limity: tablice ponad maxItems", "[fast][dto][limits]") {
    const std::string device = R"({"id":1,"name":"a","state":"active","created_at":5,"current":false})";
    auto list_of = [&](std::size_t n) {
        std::string out = R"({"items":[)";
        for (std::size_t i = 0; i < n; ++i) {
            out += (i == 0 ? "" : ",") + device;
        }
        return out + "]}";
    };
    CHECK(parse_device_list(list_of(64)).has_value());
    const auto r = parse_device_list(list_of(65));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::validation_failed);
    CHECK(r.error().pointer == "/items");

    std::string features = R"({"server_id":")" + std::string(32, 'a') +
                           R"(","api":1,"zone":"private","server_time":1,"features":[)";
    for (int i = 0; i < 17; ++i) {
        features += (i == 0 ? "" : ",") + std::string("\"gog\"");
    }
    features += "]}";
    CHECK_FALSE(parse_server_info(features).has_value());
}

TEST_CASE("DTO ostre: features musza byc unikalne i znane", "[fast][dto][strict]") {
    const std::string head =
        R"({"server_id":")" + std::string(32, 'a') + R"(","api":1,"zone":"public","server_time":1,)";
    CHECK(parse_server_info(head + R"("features":["gog","steam"]})").has_value());
    CHECK_FALSE(parse_server_info(head + R"("features":["gog","gog"]})").has_value());
    CHECK_FALSE(parse_server_info(head + R"("features":["nieznana"]})").has_value());
    CHECK_FALSE(parse_server_info(head + R"("features":[1]})").has_value());
}

TEST_CASE("DTO ostre: liczby calkowite sa scisle", "[fast][dto][strict]") {
    const auto poll = [](std::string_view id) {
        return parse_enroll_poll_request(R"({"enroll_id":)" + std::string(id) + R"(,"poll_secret":")" +
                                         std::string(43, 'b') + "\"}");
    };
    CHECK(poll("1").has_value());
    CHECK(poll("9007199254740991").has_value());
    CHECK_FALSE(poll("0").has_value());
    CHECK_FALSE(poll("-1").has_value());
    CHECK_FALSE(poll("9007199254740992").has_value());
    CHECK_FALSE(poll("18446744073709551615").has_value());  // uint64
    CHECK_FALSE(poll("1.0").has_value());
    CHECK_FALSE(poll("1e0").has_value());
    CHECK_FALSE(poll("\"1\"").has_value());
    CHECK_FALSE(poll("true").has_value());
}

TEST_CASE("DTO ostre: UnixMs od zera, poll_interval_s w zakresie", "[fast][dto][strict]") {
    const std::string head = R"({"state":"pending","server_id":")" + std::string(32, 'a') + "\"";
    CHECK(parse_enroll_response(head + R"(,"expires_at":0})").has_value());
    CHECK_FALSE(parse_enroll_response(head + R"(,"expires_at":-1})").has_value());
    CHECK(parse_enroll_response(head + R"(,"poll_interval_s":5})").has_value());
    CHECK(parse_enroll_response(head + R"(,"poll_interval_s":60})").has_value());
    CHECK_FALSE(parse_enroll_response(head + R"(,"poll_interval_s":4})").has_value());
    CHECK_FALSE(parse_enroll_response(head + R"(,"poll_interval_s":61})").has_value());
}

TEST_CASE("DTO ostre: login wedlug wzorca", "[fast][dto][strict]") {
    CHECK(parse_enroll_request(enroll_json("abc")).has_value());
    CHECK(parse_enroll_request(enroll_json("a.b_c-9")).has_value());
    CHECK(parse_enroll_request(enroll_json(std::string(32, 'a'))).has_value());
    for (const std::string& login : std::initializer_list<std::string>{
             "ab", std::string(33, 'a'), "Jan", "jan kowalski", "jan@x", "\\u0142ukasz", ""}) {
        INFO(login);
        expect_error(parse_enroll_request(enroll_json(login)), ErrorCode::validation_failed, "/login");
    }
}

TEST_CASE("DTO ostre: haslo 12..256 znakow, liczone w punktach kodowych", "[fast][dto][strict]") {
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", std::string(11, 'a'))).has_value());
    CHECK(parse_enroll_request(enroll_json("jan", std::string(12, 'a'))).has_value());
    CHECK(parse_enroll_request(enroll_json("jan", std::string(256, 'a'))).has_value());
    expect_error(parse_enroll_request(enroll_json("jan", std::string(257, 'a'))),
                 ErrorCode::validation_failed, "/password");
    // 12 liter z ogonkami = 24 bajty, ale 12 znakow.
    std::string pl;
    for (int i = 0; i < 12; ++i) {
        pl += "\xC5\x82";
    }
    CHECK(parse_enroll_request(enroll_json("jan", pl)).has_value());
    std::string pl11;
    for (int i = 0; i < 11; ++i) {
        pl11 += "\xC5\x82";
    }
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", pl11)).has_value());
}

TEST_CASE("DTO ostre: komunikat bledu nie zawiera wartosci pola", "[fast][dto][strict]") {
    const auto r = parse_enroll_request(enroll_json("jan", "krotkie"));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().reason.find("krotkie") == std::string::npos);
}

TEST_CASE("DTO ostre: nazwa urzadzenia 1..64 znakow bez znakow sterujacych", "[fast][dto][strict]") {
    CHECK(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "a")).has_value());
    CHECK(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", std::string(64, 'a'))).has_value());
    for (const std::string& name : std::initializer_list<std::string>{"", std::string(65, 'a'), "a\\u0000b",
                                                                      "a\\nb", "a\\u007fb", "a\\tb"}) {
        INFO(name);
        expect_error(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", name)),
                     ErrorCode::validation_failed, "/device_name");
    }
}

TEST_CASE("DTO ostre: kod rejestracji to 13 znakow Crockford base32", "[fast][dto][strict]") {
    const auto with_code = [](std::string_view code) {
        return parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "Laptop",
                                                R"("enroll_code":")" + std::string(code) + "\""));
    };
    CHECK(with_code("0123456789ABC").has_value());
    CHECK(with_code("ZZZZZZZZZZZZZ").has_value());
    for (const char* code : {"0123456789AB", "0123456789ABCD", "0123456789abc", "0123456789ABI",
                             "0123456789ABL", "0123456789ABO", "0123456789ABU", "0123456789AB-", ""}) {
        INFO(code);
        CHECK_FALSE(with_code(code).has_value());
    }
}

TEST_CASE("DTO ostre: tokeny maja prefiks i dlugosc", "[fast][dto][strict]") {
    const auto token = [](std::string_view value) {
        return parse_token_request(R"({"device_token":")" + std::string(value) + "\"}");
    };
    CHECK(token("esd_" + kTail).has_value());
    CHECK_FALSE(token("esa_" + kTail).has_value());  // token dostepu to nie token urzadzenia
    CHECK_FALSE(token("esd_" + kTail + "A").has_value());
    CHECK_FALSE(token("esd_" + kTail.substr(1)).has_value());
    CHECK_FALSE(token("esd_" + kTail.substr(1) + "+").has_value());
    CHECK_FALSE(token(kTail).has_value());
    CHECK_FALSE(token("").has_value());
}

TEST_CASE("DTO ostre: nieznana wartosc wyliczenia nie daje wartosci domyslnej", "[fast][dto][strict]") {
    const std::string head = R"({"items":[{"id":1,"name":"a","created_at":5,"current":false,"state":)";
    CHECK(parse_device_list(head + R"("active"}]})").has_value());
    for (const char* state : {"\"Active\"", "\"\"", "\" active\"", "\"unknown\"", "0", "null"}) {
        INFO(state);
        CHECK_FALSE(parse_device_list(head + state + "}]}").has_value());
    }
}

TEST_CASE("DTO ostre: TokenResponse wymaga stalych kontraktu", "[fast][dto][strict]") {
    TokenResponse t;
    t.access_token = "esa_" + kTail;
    t.expires_at = 1;
    t.device_id = 1;
    t.user = UserSelf{1, "jan", UserRole::user};
    const std::string good = to_json(t);
    REQUIRE(parse_token_response(good).has_value());

    auto replaced = [&](std::string_view from, std::string_view to) {
        std::string s = good;
        const auto pos = s.find(from);
        REQUIRE(pos != std::string::npos);
        s.replace(pos, from.size(), to);
        return parse_token_response(s);
    };
    CHECK_FALSE(replaced("\"Bearer\"", "\"Basic\"").has_value());
    CHECK_FALSE(replaced("\"expires_in\":3600", "\"expires_in\":3599").has_value());
    CHECK_FALSE(replaced("\"role\":\"user\"", "\"role\":\"root\"").has_value());
}

TEST_CASE("DTO ostre: Problem wymaga typu urn:es:problem i kodu z enumu", "[fast][dto][strict]") {
    const auto problem = [](std::string_view type, std::string_view code) {
        return parse_problem(R"({"type":")" + std::string(type) + R"(","title":"t","status":422,"code":")" +
                             std::string(code) + "\"}");
    };
    CHECK(problem("urn:es:problem:validation_failed", "validation_failed").has_value());
    CHECK_FALSE(problem("http://x", "validation_failed").has_value());
    CHECK_FALSE(problem("urn:es:problem:", "validation_failed").has_value());
    CHECK_FALSE(problem("urn:es:problem:validation_failed", "nope").has_value());
    CHECK_FALSE(
        parse_problem(R"({"type":"urn:es:problem:internal","title":"t","status":200,"code":"internal"})")
            .has_value());
}

TEST_CASE("DTO: ApiError z parsera mozna zamienic na Problem 422 z errors", "[fast][dto]") {
    const auto r = parse_enroll_request(enroll_json("X"));
    REQUIRE_FALSE(r.has_value());
    const Problem p = make_problem(r.error(), "req-9");
    CHECK(p.status == http_status(r.error().code));
    REQUIRE(p.errors.has_value());
    CHECK(p.errors->front().pointer == "/login");
    CHECK(p.instance == "req-9");
    CHECK(parse_problem(to_json(p)).has_value());
}

TEST_CASE("DTO: parsery odpowiedzi odrzucaja pola spoza schematu", "[fast][dto][strict]") {
    CHECK_FALSE(parse_server_info(R"({"server_id":")" + std::string(32, 'a') +
                                  R"(","api":1,"zone":"private","server_time":1,"extra":1})")
                    .has_value());
    CHECK_FALSE(parse_server_info(R"({"server_id":")" + std::string(32, 'a') +
                                  R"(","api":2,"zone":"private","server_time":1})")
                    .has_value());
    CHECK_FALSE(parse_server_info(R"({"server_id":")" + std::string(32, 'A') +
                                  R"(","api":1,"zone":"private","server_time":1})")
                    .has_value());
}

TEST_CASE("DTO: semver w ServerInfo", "[fast][dto][strict]") {
    const auto with_version = [](std::string_view v) {
        return parse_server_info(R"({"server_id":")" + std::string(32, 'a') +
                                 R"(","api":1,"zone":"private",)" + R"("server_time":1,"version":")" +
                                 std::string(v) + "\"}");
    };
    CHECK(with_version("1.0.0").has_value());
    CHECK(with_version("10.20.30-rc.1+b.7").has_value());
    for (const char* v : {"1.0", "1.0.0.0", "v1.0.0", "1.0.0-", "1.0.0+", "1.0.0 ", "", "a.b.c", "1..0"}) {
        INFO(v);
        CHECK_FALSE(with_version(v).has_value());
    }
}
