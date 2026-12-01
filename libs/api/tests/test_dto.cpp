#include "es/api/dto.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace es::api;

namespace {

const std::string kServerId(32, 'a');
const std::string kTokenTail(43, 'A');
const std::string kDeviceToken = "esd_" + kTokenTail;
const std::string kAccessToken = "esa_" + kTokenTail;
const std::string kPollSecret(43, 'b');
const std::string kSha(64, 'c');

template <class T, class Parse>
void check_round_trip(const T& value, Parse parse) {
    const std::string json = to_json(value);
    const auto parsed = parse(json);
    INFO(json);
    REQUIRE(parsed.has_value());
    CHECK(*parsed == value);
    CHECK(to_json(*parsed) == json);
}

}  // namespace

TEST_CASE("DTO round-trip: EnrollRequest", "[fast][dto]") {
    EnrollRequest r{"jan.kowalski", "bardzo-dlugie-haslo", "Pok\xC3\xB3j \xC5\x82\xC3\xB3\x64zki",
                    std::nullopt};
    check_round_trip(r, parse_enroll_request);
    r.enroll_code = "0123456789ABC";
    check_round_trip(r, parse_enroll_request);
}

TEST_CASE("DTO round-trip: EnrollPollRequest, TokenRequest i EnrollDecision", "[fast][dto]") {
    check_round_trip(EnrollPollRequest{9007199254740991, kPollSecret}, parse_enroll_poll_request);
    check_round_trip(TokenRequest{kDeviceToken}, parse_token_request);
    check_round_trip(EnrollDecision{true}, parse_enroll_decision);
    check_round_trip(EnrollDecision{false}, parse_enroll_decision);
}

TEST_CASE("DTO round-trip: EnrollResponse", "[fast][dto]") {
    EnrollResponse pending;
    pending.state = EnrollState::pending;
    pending.server_id = kServerId;
    pending.enroll_id = 7;
    pending.poll_secret = kPollSecret;
    pending.poll_interval_s = 5;
    pending.expires_at = 1700000000000;
    check_round_trip(pending, parse_enroll_response);

    EnrollResponse approved;
    approved.state = EnrollState::approved;
    approved.server_id = kServerId;
    approved.device_id = 3;
    approved.device_token = kDeviceToken;
    check_round_trip(approved, parse_enroll_response);

    EnrollResponse denied;
    denied.state = EnrollState::denied;
    denied.server_id = kServerId;
    check_round_trip(denied, parse_enroll_response);
}

TEST_CASE("DTO round-trip: ServerInfo (strefa prywatna i publiczna)", "[fast][dto]") {
    ServerInfo priv;
    priv.server_id = kServerId;
    priv.name = "EmuStart Server";
    priv.version = "1.2.3-rc.1+build.5";
    priv.zone = NetworkZone::private_;
    priv.features = std::vector<ServerFeature>{ServerFeature::gog, ServerFeature::emulation};
    priv.spki_sha256 = kSha;
    priv.server_time = 1700000000123;
    check_round_trip(priv, parse_server_info);

    ServerInfo pub;
    pub.server_id = kServerId;
    pub.zone = NetworkZone::public_;
    pub.server_time = 0;
    check_round_trip(pub, parse_server_info);
}

TEST_CASE("DTO round-trip: TokenResponse", "[fast][dto]") {
    TokenResponse t;
    t.access_token = kAccessToken;
    t.zone = NetworkZone::public_;
    t.expires_at = 1700003600000;
    t.device_id = 12;
    t.user = UserSelf{4, "admin.local", UserRole::admin};
    check_round_trip(t, parse_token_response);
    const std::string json = to_json(t);
    CHECK(json.find("\"token_type\":\"Bearer\"") != std::string::npos);
    CHECK(json.find("\"expires_in\":3600") != std::string::npos);
}

TEST_CASE("DTO round-trip: DeviceList i EnrollRequestList", "[fast][dto]") {
    DeviceList list;
    list.items.push_back(Device{1, "Salon", DeviceState::active, 100, 200, std::nullopt, true});
    list.items.push_back(Device{2, "Stary", DeviceState::revoked, 50, std::nullopt, 60, false});
    check_round_trip(list, parse_device_list);
    check_round_trip(DeviceList{}, parse_device_list);

    EnrollRequestList req;
    req.items.push_back(EnrollRequestInfo{5, 4, "jan", "Laptop", 1000, 2000, EnrollState::pending});
    check_round_trip(req, parse_enroll_request_list);
}

TEST_CASE("DTO: Device last_seen null rowna sie brakowi pola", "[fast][dto]") {
    const auto parsed = parse_device_list(
        R"({"items":[{"id":1,"name":"a","state":"active","created_at":5,"last_seen":null,"revoked_at":null,"current":false}]})");
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->items.size() == 1);
    CHECK_FALSE(parsed->items[0].last_seen.has_value());
    CHECK_FALSE(parsed->items[0].revoked_at.has_value());
}

TEST_CASE("DTO round-trip: Problem", "[fast][dto]") {
    Problem p = make_problem(ErrorCode::rate_limited, "za duzo prob", "req-1");
    p.retry_after_s = 30;
    check_round_trip(p, parse_problem);
    CHECK(p.status == 429);
    CHECK(p.type == "urn:es:problem:rate_limited");

    const Problem v = make_problem(ApiError{ErrorCode::validation_failed, "/login", "niepoprawna wartosc"});
    REQUIRE(v.errors.has_value());
    CHECK(v.errors->at(0).pointer == "/login");
    CHECK(v.status == 422);
    check_round_trip(v, parse_problem);
}

TEST_CASE("make_problem: dlugie detail i instance sa obcinane do limitow schematu", "[fast][dto]") {
    const Problem p = make_problem(ErrorCode::internal, std::string(5000, 'x'), std::string(500, 'y'));
    REQUIRE(p.detail.has_value());
    CHECK(p.detail->size() == 1024);
    CHECK(p.instance->size() == 64);
    CHECK(parse_problem(to_json(p)).has_value());
}

TEST_CASE("make_problem: obciecie nie dzieli znaku UTF-8", "[fast][dto]") {
    std::string detail(1023, 'x');
    detail += "\xC4\x85";  // 2 bajty przekraczaja limit 1024
    const Problem p = make_problem(ErrorCode::internal, detail);
    REQUIRE(p.detail.has_value());
    CHECK(p.detail->size() == 1023);
    CHECK(parse_problem(to_json(p)).has_value());
}

TEST_CASE("DTO: kazdy ErrorCode daje Problem, ktory przechodzi parse_problem", "[fast][dto]") {
    for (std::size_t i = 0; i < enum_count<ErrorCode>; ++i) {
        const auto code = static_cast<ErrorCode>(i);
        const auto parsed = parse_problem(to_json(make_problem(code)));
        INFO(to_string(code));
        REQUIRE(parsed.has_value());
        CHECK(parsed->code == code);
        CHECK(parsed->status == http_status(code));
    }
}

TEST_CASE("DTO round-trip: UpdateCheckRequest i UpdateCheckResponse", "[fast][dto]") {
    check_round_trip(UpdateCheckRequest{{{"gog:1207664663", kSha}, {"emu:retroarch:stable", kSha}}},
                     parse_update_check_request);
    check_round_trip(UpdateCheckResponse{{{"gog:1", kSha}}, {"bios:psx", "client:windows"}},
                     parse_update_check_response);
    check_round_trip(UpdateCheckResponse{}, parse_update_check_response);
}

TEST_CASE("DTO: UpdateCheckRequest odrzuca duplikat, pusta liste, zle id i hash", "[fast][dto]") {
    const auto code = [](std::string_view body) {
        const auto r = parse_update_check_request(body);
        REQUIRE_FALSE(r.has_value());
        return r.error().code;
    };
    const std::string item = R"({"package":"gog:1","index_sha256":")" + kSha + R"("})";
    CHECK(code(R"({"items":[)" + item + "," + item + "]}") == ErrorCode::validation_failed);
    CHECK(code(R"({"items":[]})") == ErrorCode::validation_failed);
    CHECK(code(R"({"items":[{"package":"gog:x","index_sha256":")" + kSha + R"("}]})") ==
          ErrorCode::validation_failed);
    CHECK(code(R"({"items":[{"package":"gog:1","index_sha256":"ABC"}]})") == ErrorCode::validation_failed);
}

TEST_CASE("DTO: id pakietu wedlug rodzaju (C-24)", "[fast][dto]") {
    CHECK(package_kind_of("gog:1207664663") == PackageKind::gog_game);
    CHECK(package_kind_of("gogr:MSVC2017_x64") == PackageKind::gog_redist);
    CHECK(package_kind_of("core:snes9x:nightly") == PackageKind::emu_core);
    CHECK(package_kind_of("client:windows") == PackageKind::client_app);
    CHECK_FALSE(package_kind_of("gog:12a").has_value());
    CHECK_FALSE(package_kind_of("gog:").has_value());
    CHECK_FALSE(package_kind_of("gog:" + std::string(21, '1')).has_value());
    CHECK_FALSE(package_kind_of("emu:RetroArch:stable").has_value());
    CHECK_FALSE(package_kind_of("emu:retroarch:beta").has_value());
    CHECK_FALSE(package_kind_of("gogr:MSVC 2017").has_value());
    CHECK_FALSE(package_kind_of("client:linux").has_value());
    CHECK_FALSE(package_kind_of("").has_value());
    CHECK_FALSE(valid_package_id(PackageKind::gog_game, "gogx:1"));
}
