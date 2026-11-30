// Przypadki brzegowe parsowania DTO (THREAT-MODEL R3-15: ścisłe parsowanie, limity, duplikaty kluczy, UTF-8,
// liczby graniczne) uzupełniające test_dto.cpp i test_dto_edge.cpp.
#include "es/api/dto.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

using namespace es::api;

namespace {

const std::string kTail(43, 'A');
const std::string kServerId(32, 'a');

// Testowe hasło z fikstury, nie dane logowania.
std::string enroll_json(std::string_view login = "jan",
                        std::string_view password = "bardzo-dlugie-haslo",  // skipcq: SCT-A000
                        std::string_view name = "Laptop") {
    return R"({"login":")" + std::string(login) + R"(","password":")" + std::string(password) +
           R"(","device_name":")" + std::string(name) + "\"}";
}

std::string device_json(std::string_view id = "1", std::string_view created = "5",
                        std::string_view extra = {}) {
    std::string out = R"({"id":)" + std::string(id) + R"(,"name":"a","state":"active","created_at":)" +
                      std::string(created) + R"(,"current":false)";
    if (!extra.empty()) {
        out += ",";
        out += extra;
    }
    return out + "}";
}

std::string list_of(const std::string& element, std::size_t n) {
    std::string out = R"({"items":[)";
    for (std::size_t i = 0; i < n; ++i) {
        out += (i == 0 ? "" : ",") + element;
    }
    return out + "]}";
}

std::string server_info(std::string_view extra = {}) {
    std::string out = R"({"server_id":")" + kServerId + R"(","api":1,"zone":"private","server_time":1)";
    if (!extra.empty()) {
        out += ",";
        out += extra;
    }
    return out + "}";
}

std::string problem_json(std::string_view extra = {}) {
    std::string out = R"({"type":"urn:es:problem:internal","title":"t","status":500,"code":"internal")";
    if (!extra.empty()) {
        out += ",";
        out += extra;
    }
    return out + "}";
}

template <class T>
concept Streamable = requires(std::ostream& os, const T& v) { os << v; };

template <class T>
ErrorCode code_of(const ParseResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

}  // namespace

// ---------------------------------------------------------------------------------------- liczby graniczne
TEST_CASE("DTO granice: Id64 i UnixMs na 2^53-1 przechodza, 2^53 i INT64_MAX nie", "[fast][dto][boundary]") {
    constexpr std::string_view kMax = "9007199254740991";
    CHECK(parse_device_list(list_of(device_json(kMax, kMax), 1)).has_value());
    CHECK(parse_device_list(list_of(device_json("1", "0"), 1)).has_value());
    for (const char* bad : {"9007199254740992", "9223372036854775807", "9223372036854775808",
                            "-9007199254740991", "-9223372036854775808", "1e3", "1E3", "0.5", "-0.0"}) {
        INFO("id/created_at = " << bad);
        CHECK_FALSE(parse_device_list(list_of(device_json(bad), 1)).has_value());
        CHECK_FALSE(parse_device_list(list_of(device_json("1", bad), 1)).has_value());
    }
}

TEST_CASE("DTO granice: kazde pole Id64 w odpowiedziach ma ten sam zakres 1..2^53-1",
          "[fast][dto][boundary]") {
    const auto resp = [](std::string_view device_id) {
        return R"({"state":"approved","server_id":")" + kServerId + R"(","device_id":)" +
               std::string(device_id) + "}";
    };
    CHECK(parse_enroll_response(resp("9007199254740991")).has_value());
    CHECK_FALSE(parse_enroll_response(resp("0")).has_value());
    CHECK_FALSE(parse_enroll_response(resp("9007199254740992")).has_value());

    const auto info = [](std::string_view user_id) {
        return R"({"id":1,"user_id":)" + std::string(user_id) +
               R"(,"login":"jan","device_name":"x","created_at":0,"expires_at":0,"state":"pending"})";
    };
    CHECK(parse_enroll_request_list(list_of(info("9007199254740991"), 1)).has_value());
    CHECK_FALSE(parse_enroll_request_list(list_of(info("0"), 1)).has_value());
    CHECK_FALSE(parse_enroll_request_list(list_of(info("9007199254740992"), 1)).has_value());

    const auto token = [](std::string_view user_id) {
        return R"({"access_token":"esa_)" + kTail +
               R"(","token_type":"Bearer","zone":"private","expires_in":3600,"expires_at":1,"device_id":1,)"
               R"("user":{"id":)" +
               std::string(user_id) + R"(,"login":"jan","role":"user"}})";
    };
    CHECK(parse_token_response(token("9007199254740991")).has_value());
    const auto zero = parse_token_response(token("0"));
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error().pointer == "/user/id");
    CHECK_FALSE(parse_token_response(token("9007199254740992")).has_value());
}

TEST_CASE("DTO granice: liczba w zlej postaci to nie liczba calkowita kontraktu", "[fast][dto][boundary]") {
    const auto poll = [](std::string_view id) {
        return parse_enroll_poll_request(R"({"enroll_id":)" + std::string(id) + R"(,"poll_secret":")" +
                                         std::string(43, 'b') + "\"}");
    };
    // Niepoprawny zapis liczby w JSON to bad_request, poprawny zapis nie-całkowity to validation_failed.
    for (const char* body : {"01", "+1", ".5", "1.", "NaN", "Infinity", "-Infinity", "0x10", "1_000"}) {
        INFO(body);
        CHECK(code_of(poll(body)) == ErrorCode::bad_request);
    }
    for (const char* body :
         {"1.5", "1e2", "123456789012345678901234567890", "-123456789012345678901234567890"}) {
        INFO(body);
        const auto r = poll(body);
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::validation_failed || r.error().code == ErrorCode::bad_request));
    }
    CHECK(code_of(poll("[1]")) == ErrorCode::validation_failed);
    CHECK(code_of(poll("{\"a\":1}")) == ErrorCode::validation_failed);
}

TEST_CASE("DTO granice: poll_interval_s i status Problem na granicach zakresu", "[fast][dto][boundary]") {
    const auto status = [](int s) {
        return parse_problem(R"({"type":"urn:es:problem:internal","title":"t","status":)" +
                             std::to_string(s) + R"(,"code":"internal"})");
    };
    // W zakresie 400..599 status musi jeszcze zgadzac sie z code (internal = 500).
    CHECK(status(500).has_value());
    CHECK(code_of(status(400)) == ErrorCode::validation_failed);
    CHECK(code_of(status(599)) == ErrorCode::validation_failed);
    CHECK_FALSE(status(399).has_value());
    CHECK_FALSE(status(600).has_value());
    CHECK_FALSE(status(std::numeric_limits<int>::max()).has_value());
    CHECK_FALSE(status(std::numeric_limits<int>::min()).has_value());
    // Wartość, która po rzutowaniu na int wpadłaby w zakres (2^32 + 500): nie może przejść.
    CHECK_FALSE(
        parse_problem(problem_json().replace(problem_json().find("500"), 3, "4294967796")).has_value());

    const auto retry = [](std::string_view n) {
        return parse_problem(problem_json(R"("retry_after_s":)" + std::string(n)));
    };
    CHECK(retry("1").has_value());
    CHECK(retry("86400").has_value());
    CHECK_FALSE(retry("0").has_value());
    CHECK_FALSE(retry("86401").has_value());
    CHECK_FALSE(retry("4294967297").has_value());  // 2^32 + 1 po rzutowaniu na int dałoby 1

    const auto interval = [](std::string_view n) {
        return parse_enroll_response(R"({"state":"pending","server_id":")" + kServerId +
                                     R"(","poll_interval_s":)" + std::string(n) + "}");
    };
    CHECK_FALSE(interval("4294967301").has_value());  // 2^32 + 5
}

TEST_CASE("DTO granice: ServerInfo.api tylko 1, takze po rzutowaniu na int", "[fast][dto][boundary]") {
    const auto with_api = [](std::string_view api) {
        return parse_server_info(R"({"server_id":")" + kServerId + R"(","api":)" + std::string(api) +
                                 R"(,"zone":"private","server_time":1})");
    };
    CHECK(with_api("1").has_value());
    CHECK_FALSE(with_api("0").has_value());
    CHECK_FALSE(with_api("2").has_value());
    CHECK_FALSE(with_api("4294967297").has_value());  // 2^32 + 1
    CHECK_FALSE(with_api("1.0").has_value());
}

// ---------------------------------------------------------------------------------------------- UTF-8
TEST_CASE("DTO UTF-8: kazda postac niepoprawnego UTF-8 to bad_request, takze w kluczu i nieznanym polu",
          "[fast][dto][utf8]") {
    const std::vector<std::string> bad = {
        "\xC0\x80",          // nadmiarowe kodowanie NUL
        "\xC1\xBF",          // nadmiarowe kodowanie
        "\xE0\x80\x80",      // nadmiarowe, 3 bajty
        "\xED\xA0\x80",      // surogat U+D800
        "\xED\xBF\xBF",      // surogat U+DFFF
        "\xF4\x90\x80\x80",  // powyzej U+10FFFF
        "\xF8\x88\x80\x80\x80",
        "\x80",  // sam bajt kontynuacji
        "\xBF",
        "\xE2\x82",  // ucieta sekwencja
        "\xF0\x9F\x98",
        "\xFF",
        "\xFE",
    };
    for (const std::string& seq : bad) {
        INFO("sekwencja o dlugosci " << seq.size() << ", pierwszy bajt "
                                     << static_cast<int>(static_cast<unsigned char>(seq[0])));
        CHECK(code_of(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "a" + seq + "b"))) ==
              ErrorCode::bad_request);
        CHECK(code_of(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo" + seq))) ==
              ErrorCode::bad_request);
        // w kluczu nieznanego pola
        CHECK(code_of(parse_enroll_decision("{\"allow\":true,\"k" + seq + "\":1}")) ==
              ErrorCode::bad_request);
        // w odpowiedzi serwera (klient)
        CHECK(code_of(parse_problem(problem_json("\"detail\":\"x" + seq + "\""))) == ErrorCode::bad_request);
    }
}

TEST_CASE("DTO UTF-8: poprawne znaki wielobajtowe przechodza i licza sie jako jeden punkt kodowy",
          "[fast][dto][utf8]") {
    // 4 bajty (poza BMP): 12 znakow = 48 bajtow, ale 12 punktow kodowych.
    std::string emoji12;
    std::string emoji11;
    for (int i = 0; i < 12; ++i) {
        emoji12 += "\xF0\x9F\x98\x80";
        if (i < 11) {
            emoji11 += "\xF0\x9F\x98\x80";
        }
    }
    CHECK(parse_enroll_request(enroll_json("jan", emoji12)).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", emoji11)).has_value());
    // Ten sam znak jako para surogatow w ucieczce 😀.
    std::string escaped12;
    for (int i = 0; i < 12; ++i) {
        escaped12 += "\\uD83D\\uDE00";
    }
    const auto parsed = parse_enroll_request(enroll_json("jan", escaped12));
    REQUIRE(parsed.has_value());
    CHECK(parsed->password == emoji12);
    // Granica U+10FFFF; U+0080..U+009F to sterujace C1 (odrzucone), U+00A0 to juz zwykly znak.
    // U+10FFFF to niewidoczny znak spoza standardu (obszar prywatny planu 16): odrzucony.
    CHECK_FALSE(
        parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "\xF4\x8F\xBF\xBF")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "\xC2\x80")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "\xC2\x9F")).has_value());
    CHECK(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "\xC2\xA0")).has_value());
}

TEST_CASE("DTO UTF-8: pojedynczy surogat w ucieczce i znaki sterujace w surowej tresci",
          "[fast][dto][utf8]") {
    for (const char* name : {"\\uD800", "\\uDC00", "\\uD83D", "\\uDE00\\uD83D", "\\uD83Dx"}) {
        INFO(name);
        const auto r = parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", name));
        REQUIRE_FALSE(r.has_value());  // bad_request (zly JSON) albo validation_failed, ale nigdy sukces
    }
    // Surowy znak sterujacy wewnatrz napisu JSON jest niepoprawnym JSON-em.
    for (const char c : {'\x01', '\n', '\t', '\x1F', '\x7F'}) {
        const std::string raw = enroll_json("jan", "bardzo-dlugie-haslo", std::string("a") + c + "b");
        const auto r = parse_enroll_request(raw);
        INFO("kod " << static_cast<int>(c));
        REQUIRE_FALSE(r.has_value());
        if (c != '\x7F') {
            CHECK(r.error().code == ErrorCode::bad_request);
        }
    }
    // Surowy bajt NUL w tresci (string_view z wbudowanym zerem) nie obcina tresci.
    const std::string with_nul = std::string("{\"allow\":true}") + '\0' + "x";
    CHECK(code_of(parse_enroll_decision(std::string_view(with_nul.data(), with_nul.size()))) ==
          ErrorCode::bad_request);
    const std::string trailing_nul = std::string("{\"allow\":true}") + '\0';
    CHECK(code_of(parse_enroll_decision(std::string_view(trailing_nul.data(), trailing_nul.size()))) ==
          ErrorCode::bad_request);
}

TEST_CASE("DTO UTF-8: ucieczka NUL i znakow sterujacych w nazwie urzadzenia i NUL w hasle sa odrzucone",
          "[fast][dto][utf8]") {
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "a\\u0000b")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "a\\u001Fb")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "a\\u007Fb")).has_value());
    // Haslo moze zawierac dowolne znaki poza NUL (wzorzec ogranicza dlugosc); sekretu nie normalizujemy.
    CHECK_FALSE(parse_enroll_request(enroll_json("jan", "bardzo-dlugie\\u0000haslo")).has_value());
    const auto p = parse_enroll_request(enroll_json("jan", "spacja i \\\"cudzyslow\\\" i \\\\ ukosnik"));
    REQUIRE(p.has_value());
    CHECK(p->password == "spacja i \"cudzyslow\" i \\ ukosnik");
}

// ------------------------------------------------------------------------------------ duplikaty kluczy
TEST_CASE("DTO duplikaty: ten sam klucz zapisany ucieczka jest duplikatem", "[fast][dto][duplicates]") {
    // "allow" == "allow"
    const auto r = parse_enroll_decision(R"({"allow":true,"allow":false})");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::validation_failed);
    CHECK(r.error().pointer.empty());  // duplikat dotyczy calej tresci, a nie "nieznanego pola"
    CHECK(code_of(parse_enroll_decision(R"({"allow":true,"allow":false})")) == ErrorCode::validation_failed);
    CHECK(code_of(parse_enroll_decision(R"({"allow":true,"allow":false})")) == ErrorCode::validation_failed);
}

TEST_CASE("DTO duplikaty: duplikat w obiekcie zagniezdzonym, w elemencie tablicy i w nieznanym polu",
          "[fast][dto][duplicates]") {
    const auto in_item = parse_device_list(list_of(device_json("1", "5", R"("name":"b")"), 1));
    REQUIRE_FALSE(in_item.has_value());
    CHECK(in_item.error().code == ErrorCode::validation_failed);
    CHECK(in_item.error().pointer.empty());

    const auto second_item =
        parse_device_list(R"({"items":[)" + device_json() + "," + device_json("2", "5", R"("id":3)") + "]}");
    REQUIRE_FALSE(second_item.has_value());
    CHECK(second_item.error().pointer.empty());

    const auto nested = parse_token_response(
        R"({"access_token":"esa_)" + kTail +
        R"(","token_type":"Bearer","zone":"private","expires_in":3600,"expires_at":1,"device_id":1,)"
        R"("user":{"id":1,"login":"jan","role":"user","role":"admin"}})");
    REQUIRE_FALSE(nested.has_value());
    CHECK(nested.error().pointer.empty());

    // Powtorzone nieznane pole: nadal duplikat (wykrywane przed porownaniem ze schematem).
    const auto unknown = parse_enroll_decision(R"({"allow":true,"x":1,"x":2})");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().pointer.empty());
}

TEST_CASE("DTO duplikaty: duplikat takze miedzy polami z wartoscia null i z roznymi typami",
          "[fast][dto][duplicates]") {
    CHECK_FALSE(
        parse_enroll_request(
            R"({"login":"jan","password":"bardzo-dlugie-haslo","device_name":"x","enroll_code":null,"enroll_code":"0123456789ABC"})")
            .has_value());
    CHECK_FALSE(parse_enroll_decision(R"({"allow":false,"allow":true})").has_value());  // ostatni nie wygrywa
    CHECK_FALSE(parse_enroll_decision(R"({"allow":true,"allow":"x"})").has_value());
}

TEST_CASE("DTO duplikaty: ukosniki i cudzyslowy w kluczach nie myla detektora", "[fast][dto][duplicates]") {
    // Klucz konczacy sie ukosnikiem wstecznym: "x\\" - po nim `,` nie jest cytowany.
    const auto dup = parse_enroll_decision(R"({"allow":true,"x\\":1,"x\\":2})");
    REQUIRE_FALSE(dup.has_value());
    CHECK(dup.error().pointer.empty());  // duplikat
    // Rozne klucze "x\\" i "x\"" to nie duplikat, tylko nieznane pole (pointer wskazuje klucz).
    const auto distinct = parse_enroll_decision(R"({"allow":true,"x\\":1,"x\"":2})");
    REQUIRE_FALSE(distinct.has_value());
    CHECK_FALSE(distinct.error().pointer.empty());
    // Napis-wartosc wygladajacy jak JSON z duplikatami nie jest obiektem.
    const auto text = parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", R"({\"a\":1,\"a\":2})"));
    CHECK(text.has_value());
    // Wartosc napisowa z dwukropkiem po cudzyslowie nie jest kluczem.
    const auto colon = parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "\\\":\\\":"));
    CHECK(colon.has_value());
    // Ten sam klucz w sasiednich obiektach tablicy i w obiekcie zewnetrznym to nie duplikat.
    CHECK(parse_device_list(R"({"items":[)" + device_json() + "," + device_json("2") + "]}").has_value());
}

TEST_CASE("DTO duplikaty: wiele kluczy w jednym obiekcie przy limicie odpowiedzi konczy sie bledem",
          "[fast][dto][duplicates][limits]") {
    // ~60 000 roznych nieznanych kluczy w odpowiedzi 1 MiB: bez duplikatow, ale z nieznanymi polami.
    std::string body = "{";
    for (int i = 0; i < 60000; ++i) {
        body += (i == 0 ? "" : ",") + std::string("\"k") + std::to_string(i) + "\":1";
    }
    body += "}";
    REQUIRE(body.size() < kMaxResponseBody);
    const auto r = parse_device_list(body);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::validation_failed);
    // Ten sam obiekt z jednym duplikatem na samym koncu. Duze obiekty Boost.JSON deduplikuje po cichu, wiec
    // tylko wlasny detektor je wychwytuje (male obiekty lapie dodatkowo `Obj::finish`).
    std::string with_dup = body;
    with_dup.pop_back();
    with_dup += ",\"\u006b0\":2}";
    const auto d = parse_device_list(with_dup);
    REQUIRE_FALSE(d.has_value());
    CHECK(d.error().pointer.empty());
    // To samo, gdy powtorzony klucz jest zapisany ucieczka (zapis \u006b0 to k0).
    std::string with_escaped_dup = body;
    with_escaped_dup.pop_back();
    with_escaped_dup += ",\"\\u006b0\":2}";
    const auto e = parse_device_list(with_escaped_dup);
    REQUIRE_FALSE(e.has_value());
    CHECK(e.error().pointer.empty());
    // Klucze z ucieczka cudzyslowu i ukosnika wstecznego ("q\"q" oraz "q\\") powtorzone na koncu.
    for (const char* key : {"q\\\"q", "q\\\\", "q\\\\\\\"x"}) {
        std::string with_quote_dup = body;
        with_quote_dup.pop_back();
        with_quote_dup += std::string(",\"") + key + "\":1,\"" + key + "\":2}";
        INFO(with_quote_dup.substr(with_quote_dup.size() - 30));
        const auto q = parse_device_list(with_quote_dup);
        REQUIRE_FALSE(q.has_value());
        CHECK(q.error().pointer.empty());
    }
}

// ---------------------------------------------------------------------------------------------- limity
TEST_CASE("DTO limity: odpowiedz dokladnie na limicie 1 MiB jest parsowana, 1 MiB + 1 odrzucona",
          "[fast][dto][limits]") {
    std::string body = R"({"items":[]})";
    body.resize(kMaxResponseBody, ' ');
    REQUIRE(body.size() == kMaxResponseBody);
    CHECK(parse_device_list(body).has_value());  // białe znaki po JSON są dozwolone
    body.push_back(' ');
    CHECK(code_of(parse_device_list(body)) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_problem(body)) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_server_info(body)) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_enroll_response(body)) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_token_response(body)) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_enroll_request_list(body)) == ErrorCode::limit_exceeded);
}

TEST_CASE("DTO limity: poprawne zadanie przy limicie trasy; wypelnienie spacjami do limitu przechodzi",
          "[fast][dto][limits]") {
    const std::size_t enroll_max = route(RouteId::enrollDevice).max_body;
    std::string body = enroll_json();
    body.resize(enroll_max, ' ');
    CHECK(parse_enroll_request(body).has_value());
    body.push_back(' ');
    CHECK(code_of(parse_enroll_request(body)) == ErrorCode::limit_exceeded);

    const std::size_t decision_max = route(RouteId::decidePendingDevice).max_body;
    std::string decision = R"({"allow":true})";
    decision.resize(decision_max, '\n');
    CHECK(parse_enroll_decision(decision).has_value());
    decision.push_back('\n');
    CHECK(code_of(parse_enroll_decision(decision)) == ErrorCode::limit_exceeded);
}

TEST_CASE("DTO limity: limity parserow zadan sa brane z tabeli tras", "[fast][dto][limits]") {
    const auto over = [](RouteId id) { return std::string(route(id).max_body + 1U, ' '); };
    const auto at = [](RouteId id) { return std::string(route(id).max_body, ' '); };
    CHECK(code_of(parse_enroll_request(over(RouteId::enrollDevice))) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_enroll_poll_request(over(RouteId::pollEnrollment))) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_token_request(over(RouteId::issueAccessToken))) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_enroll_decision(over(RouteId::decidePendingDevice))) == ErrorCode::limit_exceeded);
    CHECK(code_of(parse_enroll_request(at(RouteId::enrollDevice))) == ErrorCode::bad_request);
    CHECK(code_of(parse_enroll_poll_request(at(RouteId::pollEnrollment))) == ErrorCode::bad_request);
    CHECK(code_of(parse_token_request(at(RouteId::issueAccessToken))) == ErrorCode::bad_request);
    CHECK(code_of(parse_enroll_decision(at(RouteId::decidePendingDevice))) == ErrorCode::bad_request);
}

TEST_CASE("DTO limity: tablice na maxItems i o jeden wiecej", "[fast][dto][limits]") {
    const std::string info =
        R"({"id":1,"user_id":2,"login":"jan","device_name":"x","created_at":0,"expires_at":0,"state":"pending"})";
    CHECK(parse_enroll_request_list(list_of(info, kMaxEnrollRequests)).has_value());
    const auto over = parse_enroll_request_list(list_of(info, kMaxEnrollRequests + 1));
    REQUIRE_FALSE(over.has_value());
    CHECK(over.error().code == ErrorCode::validation_failed);
    CHECK(over.error().pointer == "/items");

    const std::string error = R"({"pointer":"/a","reason":"b"})";
    const auto errors = [&](std::size_t n) {
        std::string arr = "\"errors\":[";
        for (std::size_t i = 0; i < n; ++i) {
            arr += (i == 0 ? "" : ",") + error;
        }
        return parse_problem(problem_json(arr + "]"));
    };
    CHECK(errors(kMaxProblemErrors).has_value());
    const auto too_many = errors(kMaxProblemErrors + 1);
    REQUIRE_FALSE(too_many.has_value());
    CHECK(too_many.error().pointer == "/errors");
    CHECK(errors(0).has_value());
}

TEST_CASE("DTO limity: features powyzej 16 to blad limitu, nie tylko duplikatu", "[fast][dto][limits]") {
    // ServerFeature ma 6 wartosci, wiec 17 elementow zawsze zawiera duplikaty; limit musi byc sprawdzony
    // wczesniej (powod "za duzo elementow", a nie "powtorzone elementy").
    std::string arr = "\"features\":[";
    for (int i = 0; i < 17; ++i) {
        arr += (i == 0 ? "" : ",") + std::string("\"gog\"");
    }
    const auto r = parse_server_info(server_info(arr + "]"));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().pointer == "/features");
    CHECK(r.error().reason.find("za du") == 0);
    // 16 roznych nie istnieje (tylko 6 wartosci), a 6 roznych przechodzi.
    CHECK(parse_server_info(
              server_info(
                  R"("features":["gog","steam","emulation","gog_adopt","client_updates","public_access"])"))
              .has_value());
    CHECK(parse_server_info(server_info(R"("features":[])")).has_value());
}

TEST_CASE("DTO limity: bardzo gleboki JSON w granicach limitu trasy nie przepelnia stosu",
          "[fast][dto][limits]") {
    for (const char open : {'[', '{'}) {
        std::string body;
        const std::size_t n = (route(RouteId::enrollDevice).max_body - 20U) / 2U;
        if (open == '[') {
            body.assign(n, '[');
            body.append(n, ']');
        } else {
            for (std::size_t i = 0; i < n / 5; ++i) {
                body += "{\"a\":";
            }
            body += "1";
            body.append(n / 5, '}');
        }
        REQUIRE(body.size() <= route(RouteId::enrollDevice).max_body);
        CHECK(code_of(parse_enroll_request(body)) == ErrorCode::limit_exceeded);
    }
    // To samo przy limicie odpowiedzi (1 MiB) po stronie klienta.
    std::string huge(kMaxResponseBody / 2U, '[');
    huge.append(kMaxResponseBody / 2U, ']');
    CHECK(code_of(parse_device_list(huge)) == ErrorCode::limit_exceeded);
}

TEST_CASE("DTO limity: granica glebokosci 8 poziomow", "[fast][dto][limits]") {
    // `max_depth = 8`: obiekt korzenia + 7 zagniezdzonych jeszcze sie parsuje (a potem jest nieznanym polem),
    // 9 poziomow to juz limit_exceeded.
    const auto nested = [](int levels) {
        std::string body = R"({"allow":true,"x":)";
        for (int i = 1; i < levels; ++i) {
            body += "[";
        }
        body += "1";
        for (int i = 1; i < levels; ++i) {
            body += "]";
        }
        return body + "}";
    };
    CHECK(code_of(parse_enroll_decision(nested(7))) == ErrorCode::validation_failed);
    CHECK(code_of(parse_enroll_decision(nested(9))) == ErrorCode::limit_exceeded);
}

// --------------------------------------------------------------------------------- strukturalne nie-OK
TEST_CASE("DTO scisle: null w polu wymaganym to blad, null w opcjonalnym to brak", "[fast][dto][strict]") {
    CHECK_FALSE(
        parse_enroll_poll_request(R"({"enroll_id":null,"poll_secret":")" + std::string(43, 'b') + "\"}")
            .has_value());
    CHECK_FALSE(parse_token_request(R"({"device_token":null})").has_value());
    const auto code_null = parse_enroll_request(
        R"({"login":"jan","password":"bardzo-dlugie-haslo","device_name":"x","enroll_code":null})");
    REQUIRE(code_null.has_value());
    CHECK_FALSE(code_null->enroll_code.has_value());
    // Po round-tripie pole null znika: to_json pomija puste opcjonalne.
    CHECK(to_json(*code_null).find("enroll_code") == std::string::npos);

    const auto response = parse_enroll_response(
        R"({"state":"denied","server_id":")" + kServerId +
        R"(","enroll_id":null,"poll_secret":null,"poll_interval_s":null,"expires_at":null,"device_id":null,"device_token":null})");
    REQUIRE(response.has_value());
    CHECK_FALSE(response->device_token.has_value());
    CHECK_FALSE(response->enroll_id.has_value());
}

TEST_CASE("DTO scisle: tablice i elementy zlego typu", "[fast][dto][strict]") {
    CHECK(code_of(parse_device_list(R"({"items":{}})")) == ErrorCode::validation_failed);
    CHECK(code_of(parse_device_list(R"({"items":null})")) == ErrorCode::validation_failed);
    CHECK(code_of(parse_device_list(R"({"items":"[]"})")) == ErrorCode::validation_failed);
    CHECK(code_of(parse_device_list(R"({})")) == ErrorCode::validation_failed);
    const auto bad_item = parse_device_list(R"({"items":[1]})");
    REQUIRE_FALSE(bad_item.has_value());
    CHECK(bad_item.error().pointer == "/items/0");
    const auto null_item = parse_device_list(R"({"items":[)" + device_json() + R"(,null]})");
    REQUIRE_FALSE(null_item.has_value());
    CHECK(null_item.error().pointer == "/items/1");
    CHECK(code_of(parse_device_list(R"({"items":[],"items":[]})")) == ErrorCode::validation_failed);
    const auto nested_unknown = parse_token_response(
        R"({"access_token":"esa_)" + kTail +
        R"(","token_type":"Bearer","zone":"private","expires_in":3600,"expires_at":1,"device_id":1,)"
        R"("user":{"id":1,"login":"jan","role":"user","extra":1}})");
    REQUIRE_FALSE(nested_unknown.has_value());
    CHECK(nested_unknown.error().pointer == "/user/extra");
}

TEST_CASE("DTO scisle: wartosci bez bialych znakow i tylko biale znaki wokol JSON", "[fast][dto][strict]") {
    CHECK(parse_enroll_decision(" \t\r\n{\"allow\":true}\r\n ").has_value());
    CHECK(code_of(parse_enroll_decision("\v{\"allow\":true}")) == ErrorCode::bad_request);
    CHECK(code_of(parse_enroll_decision("{\"allow\":true}\f")) == ErrorCode::bad_request);
    CHECK(code_of(parse_enroll_decision("   ")) == ErrorCode::bad_request);
    // Login/hasło/nazwa z otaczajacymi spacjami nie sa przycinane po cichu.
    CHECK_FALSE(parse_enroll_request(enroll_json(" jan")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan ")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan\\n")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan\\u0000")).has_value());
    CHECK_FALSE(parse_enroll_request(enroll_json("jan\\u0000admin")).has_value());
}

TEST_CASE("DTO scisle: wzorce hex i base64url, wielkosc liter i znaki spoza alfabetu",
          "[fast][dto][strict]") {
    const auto sha = [](std::string_view v) {
        return parse_server_info(server_info(R"("spki_sha256":")" + std::string(v) + "\""));
    };
    CHECK(sha(std::string(64, 'f')).has_value());
    CHECK_FALSE(sha(std::string(64, 'F')).has_value());
    CHECK_FALSE(sha(std::string(63, 'f')).has_value());
    CHECK_FALSE(sha(std::string(65, 'f')).has_value());
    CHECK_FALSE(sha(std::string(63, 'f') + "g").has_value());
    CHECK_FALSE(sha("").has_value());

    const auto poll = [](std::string_view secret) {
        return parse_enroll_poll_request(R"({"enroll_id":1,"poll_secret":")" + std::string(secret) + "\"}");
    };
    CHECK(poll(std::string(41, 'a') + "_-").has_value());
    CHECK_FALSE(poll(std::string(41, 'a') + "+/").has_value());
    CHECK_FALSE(poll(std::string(42, 'a') + "=").has_value());
    CHECK_FALSE(poll(std::string(42, 'a')).has_value());
    CHECK_FALSE(poll(std::string(44, 'a')).has_value());
    CHECK_FALSE(poll(std::string(42, 'a') + "\\u0142").has_value());  // 43 znaki, ale nie z alfabetu
    CHECK_FALSE(poll(std::string(42, 'a') + "\\u0000").has_value());
}

TEST_CASE("DTO scisle: Problem - granice dlugosci tekstow i pointer w errors", "[fast][dto][strict]") {
    CHECK(parse_problem(problem_json("\"detail\":\"" + std::string(1024, 'x') + "\"")).has_value());
    CHECK_FALSE(parse_problem(problem_json("\"detail\":\"" + std::string(1025, 'x') + "\"")).has_value());
    CHECK(parse_problem(problem_json("\"instance\":\"" + std::string(64, 'x') + "\"")).has_value());
    CHECK_FALSE(parse_problem(problem_json("\"instance\":\"" + std::string(65, 'x') + "\"")).has_value());
    CHECK_FALSE(parse_problem(R"({"type":"urn:es:problem:internal","title":")" + std::string(129, 'x') +
                              R"(","status":500,"code":"internal"})")
                    .has_value());
    const auto err = [](std::size_t n) {
        return parse_problem(
            problem_json(R"("errors":[{"pointer":")" + std::string(n, 'p') + R"(","reason":"r"}])"));
    };
    CHECK(err(256).has_value());
    CHECK_FALSE(err(257).has_value());
    // `type` z wielka litera, zbyt dlugi, z dwukropkiem w koncowce.
    for (const char* type : {"urn:es:problem:Internal", "urn:es:problem:internal:x",
                             "URN:es:problem:internal", "urn:es:problem:in-ternal"}) {
        INFO(type);
        CHECK_FALSE(parse_problem(R"({"type":")" + std::string(type) +
                                  R"(","title":"t","status":500,"code":"internal"})")
                        .has_value());
    }
    CHECK_FALSE(parse_problem(R"({"type":"urn:es:problem:)" + std::string(33, 'a') +
                              R"(","title":"t","status":500,"code":"internal"})")
                    .has_value());
}

// -------------------------------------------------------------------------------------- round-trip
TEST_CASE("DTO round-trip: wartosci maksymalne we wszystkich polach liczbowych", "[fast][dto][roundtrip]") {
    constexpr std::int64_t kMax = kMaxId;
    EnrollPollRequest poll{kMax, std::string(43, '_')};
    const auto p = parse_enroll_poll_request(to_json(poll));
    REQUIRE(p.has_value());
    CHECK(*p == poll);

    EnrollResponse resp;
    resp.state = EnrollState::approved;
    resp.server_id = kServerId;
    resp.enroll_id = kMax;
    resp.poll_secret = std::string(43, '-');
    resp.poll_interval_s = 60;
    resp.expires_at = kMax;
    resp.device_id = kMax;
    resp.device_token = "esd_" + std::string(43, '_');
    const auto r = parse_enroll_response(to_json(resp));
    REQUIRE(r.has_value());
    CHECK(*r == resp);

    Device d{kMax, std::string(64, 'n'), DeviceState::revoked, kMax, kMax, 0, true};
    DeviceList list;
    list.items.assign(kMaxDevices, d);
    const auto l = parse_device_list(to_json(list));
    REQUIRE(l.has_value());
    CHECK(*l == list);
    CHECK(l->items.size() == kMaxDevices);

    EnrollRequestList reqs;
    reqs.items.assign(kMaxEnrollRequests,
                      EnrollRequestInfo{kMax, kMax, std::string(32, 'z'), std::string(64, 'n'), 0, kMax,
                                        EnrollState::expired});
    const auto q = parse_enroll_request_list(to_json(reqs));
    REQUIRE(q.has_value());
    CHECK(*q == reqs);
}

TEST_CASE("DTO round-trip: kazda wartosc kazdego enumu uzywanego w DTO", "[fast][dto][roundtrip]") {
    for (std::size_t i = 0; i < enum_count<DeviceState>; ++i) {
        const Device d{1, "a", static_cast<DeviceState>(i), 0, std::nullopt, std::nullopt, false};
        const auto parsed = parse_device_list(to_json(DeviceList{{d}}));
        REQUIRE(parsed.has_value());
        CHECK(parsed->items.at(0) == d);
    }
    for (std::size_t i = 0; i < enum_count<EnrollState>; ++i) {
        const EnrollRequestInfo e{1, 1, "jan", "x", 0, 0, static_cast<EnrollState>(i)};
        const auto parsed = parse_enroll_request_list(to_json(EnrollRequestList{{e}}));
        REQUIRE(parsed.has_value());
        CHECK(parsed->items.at(0) == e);

        EnrollResponse resp;
        resp.state = static_cast<EnrollState>(i);
        resp.server_id = kServerId;
        const auto rp = parse_enroll_response(to_json(resp));
        REQUIRE(rp.has_value());
        CHECK(*rp == resp);
    }
    for (std::size_t i = 0; i < enum_count<UserRole>; ++i) {
        for (std::size_t z = 0; z < enum_count<NetworkZone>; ++z) {
            TokenResponse t;
            t.access_token = "esa_" + kTail;
            t.zone = static_cast<NetworkZone>(z);
            t.expires_at = 1;
            t.device_id = 1;
            t.user = UserSelf{1, "jan", static_cast<UserRole>(i)};
            const auto parsed = parse_token_response(to_json(t));
            REQUIRE(parsed.has_value());
            CHECK(*parsed == t);

            ServerInfo s;
            s.server_id = kServerId;
            s.zone = static_cast<NetworkZone>(z);
            const auto sp = parse_server_info(to_json(s));
            REQUIRE(sp.has_value());
            CHECK(*sp == s);
        }
    }
    for (std::size_t i = 0; i < enum_count<ServerFeature>; ++i) {
        ServerInfo s;
        s.server_id = kServerId;
        s.features = std::vector<ServerFeature>{static_cast<ServerFeature>(i)};
        const auto parsed = parse_server_info(to_json(s));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == s);
    }
}

TEST_CASE("DTO round-trip: znaki specjalne w napisach i kolejnosc features", "[fast][dto][roundtrip]") {
    EnrollRequest r;
    r.login = "a.b_c-9";
    r.password = "p\"a\\s/s\xE2\x80\xA8 \xF0\x9F\x98\x80 \xC4\x85\xC4\x99 12345";
    r.device_name = "N\"a\\z/wa <b>&amp;</b> \xC5\x82";
    r.enroll_code = "ABCDEFGHJKMNP";
    const auto parsed = parse_enroll_request(to_json(r));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == r);

    ServerInfo s;
    s.server_id = kServerId;
    s.name = "Serwer \"salon\"\\ \xC5\xBC";
    s.features = std::vector<ServerFeature>{ServerFeature::public_access, ServerFeature::gog};  // kolejnosc
    const auto sp = parse_server_info(to_json(s));
    REQUIRE(sp.has_value());
    CHECK(*sp == s);
    CHECK(sp->features->front() == ServerFeature::public_access);
}

TEST_CASE("DTO round-trip: Problem z pelnym zestawem pol i znakami specjalnymi", "[fast][dto][roundtrip]") {
    Problem p = make_problem(ErrorCode::validation_failed, "Zly \"login\" \\ \xC5\x82", "req/\xC3\xB3");
    p.errors = std::vector<ProblemError>{{"/a~0b/~1c", "powod \"1\""}, {"", "calosc"}};
    p.retry_after_s = 86400;
    const auto parsed = parse_problem(to_json(p));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == p);
    CHECK(to_json(*parsed) == to_json(p));
}

TEST_CASE("DTO round-trip: make_problem(ApiError) z parsera zawsze przechodzi parse_problem",
          "[fast][dto][roundtrip]") {
    // Wskaznik do pola z dlugim, niezaufanym kluczem jest obcinany, a Problem dalej poprawny.
    const std::string long_key(5000, 'k');
    const auto r = parse_enroll_decision("{\"allow\":true,\"" + long_key + "\":1}");
    REQUIRE_FALSE(r.has_value());
    const Problem p = make_problem(r.error());
    REQUIRE(p.errors.has_value());
    CHECK(p.errors->front().pointer.size() <= 256);
    CHECK(parse_problem(to_json(p)).has_value());
    // Klucz ze znakami JSON Pointer.
    const auto pointer = parse_enroll_decision(R"({"allow":true,"a~b/c":1})");
    REQUIRE_FALSE(pointer.has_value());
    CHECK(pointer.error().pointer == "/a~0b~1c");
    CHECK(parse_problem(to_json(make_problem(pointer.error()))).has_value());
}

// ------------------------------------------------------------------------- brak wycieku wartosci pol
TEST_CASE("DTO sekrety: ApiError nie zawiera wartosci pola ani w reason, ani w pointer",
          "[fast][dto][secrets]") {
    // Kanarek: sztuczna wartość pola, nie sekret (sprawdzamy, że nie wraca w komunikacie błędu).
    const std::string kanarek = "TajneHaslo-Kanarek-8f3a";  // skipcq: SCT-A000
    const auto check = [&](const std::string& body, const auto& parse) {
        const auto r = parse(body);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().reason.find(kanarek) == std::string::npos);
        CHECK(r.error().pointer.find(kanarek) == std::string::npos);
        const std::string problem = to_json(make_problem(r.error()));
        CHECK(problem.find(kanarek) == std::string::npos);
    };
    check(enroll_json("jan", kanarek.substr(0, 11)), parse_enroll_request);  // za krotkie haslo
    check(enroll_json(kanarek), parse_enroll_request);                       // zly login
    check(R"({"device_token":")" + kanarek + "\"}", parse_token_request);
    check(R"({"enroll_id":1,"poll_secret":")" + kanarek + "\"}", parse_enroll_poll_request);
    check(R"({"device_token":"esd_)" + kTail + R"(","x":")" + kanarek + "\"}", parse_token_request);
}

TEST_CASE("DTO sekrety: DTO z sekretami nie da sie wypisac do strumienia", "[fast][dto][secrets]") {
    // Brak operator<< dla DTO z sekretami: wypisanie nie skompiluje sie (THREAT-MODEL R2-04).
    STATIC_REQUIRE_FALSE(Streamable<EnrollRequest>);
    STATIC_REQUIRE_FALSE(Streamable<TokenRequest>);
    STATIC_REQUIRE_FALSE(Streamable<TokenResponse>);
    STATIC_REQUIRE_FALSE(Streamable<EnrollResponse>);
    STATIC_REQUIRE_FALSE(Streamable<EnrollPollRequest>);
}

// ---------------------------------------------------------------------- utwardzenie 3.0 (przeglad)
TEST_CASE("DTO nazwa urzadzenia: znaki bidi, zerowej szerokosci i separatory wiersza sa odrzucone",
          "[fast][dto][utf8]") {
    // U+0085 (C1), U+061C, U+200B..U+200F, U+2028/2029, U+202A..U+202E, U+2060, U+2066..U+2069, U+FEFF.
    for (const char* cp : {"\\u0085", "\\u061C", "\\u200B", "\\u200C", "\\u200D", "\\u200E", "\\u200F",
                           "\\u2028", "\\u2029", "\\u202A", "\\u202B", "\\u202C", "\\u202D", "\\u202E",
                           "\\u2060", "\\u2066", "\\u2067", "\\u2068", "\\u2069", "\\uFEFF"}) {
        INFO(cp);
        const auto r =
            parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", std::string("Lap") + cp + "top"));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::validation_failed);
    }
    // Ten sam znak zapisany surowo w UTF-8 (U+202E = E2 80 AE).
    CHECK_FALSE(
        parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", "Lap\xE2\x80\xAEtop")).has_value());
    // Sasiedzi zakresow przechodza: U+00A0, U+200A, U+2030, U+2070, U+FEFE.
    for (const char* cp : {"\\u00A0", "\\u200A", "\\u2030", "\\u2070", "\\uFEFE"}) {
        INFO(cp);
        CHECK(parse_enroll_request(enroll_json("jan", "bardzo-dlugie-haslo", std::string("Lap") + cp + "top"))
                  .has_value());
    }
}

TEST_CASE("DTO liczby: -0 jest odrzucone, -0 w napisie i 0 nie", "[fast][dto][strict]") {
    CHECK(code_of(parse_enroll_decision(R"({"allow":true,"x":-0})")) == ErrorCode::validation_failed);
    CHECK(code_of(parse_enroll_decision(R"({"allow":true,"x":[1,-0]})")) == ErrorCode::validation_failed);
    // -0 w napisie (takze po ucieczce cudzyslowu) i zwykle 0: blad jest inny (nieznane pole), nie o -0.
    for (const char* body :
         {R"({"allow":true,"x":"a\"-0"})", R"({"allow":true,"x":0})", R"({"allow":true,"x":-0.5})"}) {
        INFO(body);
        const auto r = parse_enroll_decision(body);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().reason.find("-0") == std::string::npos);
    }
}

TEST_CASE("DTO wskaznik bledu: znak sterujacy w kluczu jest zapisany jako ucieczka", "[fast][dto][strict]") {
    const auto r = parse_enroll_decision(R"({"allow":true,"a\u0001b":1})");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().pointer == R"(/a\u0001b)");
}

// ------------------------------------------------------------------------------------ po code review PR #4
TEST_CASE("DTO nazwa urzadzenia: znaki tagow, selektory wariantow, wypelniacze i miekki dywiz sa odrzucone",
          "[fast][dto][utf8]") {
    // U+E0020 (tag), U+E0100 (selektor wariantu), U+FE0F, U+3164 i U+FFA0 (wypelniacze), U+00AD, U+034F,
    // U+180E, U+2061, U+206F, U+E000 (obszar prywatny), U+FFF9.
    for (const char* cp : {"\\uDB40\\uDC20", "\\uDB40\\uDD00", "\\uFE0F", "\\u3164", "\\uFFA0", "\\u00AD",
                           "\\u034F", "\\u180E", "\\u2061", "\\u206F", "\\uE000", "\\uFFF9"}) {
        INFO(cp);
        CHECK(code_of(parse_enroll_request(
                  enroll_json("jan", "bardzo-dlugie-haslo", std::string("Lap") + cp + "top"))) ==
              ErrorCode::validation_failed);
    }
}

TEST_CASE("DTO liczby: ujemny wykladnik to nie -0", "[fast][dto][strict]") {
    const auto r = parse_enroll_decision(R"({"allow":true,"x":1e-05})");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().reason.find("-0") == std::string::npos);
}

TEST_CASE("DTO odpowiedz enrollment: token i urzadzenie tylko przy approved", "[fast][dto][strict]") {
    const auto body = [](std::string_view state, std::string_view extra) {
        return R"({"state":")" + std::string(state) + R"(","server_id":")" + kServerId + "\"" +
               std::string(extra) + "}";
    };
    const std::string token = R"(,"device_token":"esd_)" + kTail + "\"";
    CHECK(parse_enroll_response(body("approved", token + R"(,"device_id":3)")).has_value());
    CHECK(code_of(parse_enroll_response(body("pending", token))) == ErrorCode::validation_failed);
    CHECK(code_of(parse_enroll_response(body("denied", R"(,"device_id":3)"))) ==
          ErrorCode::validation_failed);
    CHECK(parse_enroll_response(body("pending", "")).has_value());
}

TEST_CASE("DTO Problem: type i status musza zgadzac sie z code", "[fast][dto][strict]") {
    const auto problem = [](std::string_view type, int status, std::string_view code) {
        return parse_problem(R"({"type":"urn:es:problem:)" + std::string(type) +
                             R"(","title":"t","status":)" + std::to_string(status) + R"(,"code":")" +
                             std::string(code) + "\"}");
    };
    CHECK(problem("forbidden", 403, "forbidden").has_value());
    CHECK(problem("bad_request", 415, "bad_request").has_value());
    CHECK(code_of(problem("not_found", 403, "forbidden")) == ErrorCode::validation_failed);
    CHECK(code_of(problem("forbidden", 401, "forbidden")) == ErrorCode::validation_failed);
    CHECK(code_of(problem("forbidden", 415, "forbidden")) == ErrorCode::validation_failed);
    CHECK(problem("limit_exceeded", 431, "limit_exceeded").has_value());
    CHECK(code_of(problem("limit_exceeded", 415, "limit_exceeded")) == ErrorCode::validation_failed);
}
