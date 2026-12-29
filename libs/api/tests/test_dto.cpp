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

TEST_CASE("DTO round-trip: panel lokalny (konta, kody, urzadzenia, sekrety)", "[fast][dto][admin]") {
    const AdminUser alice{7, "alice", UserRole::admin, "76561198000000001", 1000, std::nullopt, 2};
    check_round_trip(alice, parse_admin_user);
    check_round_trip(
        AdminUserPage{{alice, AdminUser{8, "bob", UserRole::user, std::nullopt, 5, 9, 0}}, std::nullopt},
        parse_admin_user_page);
    check_round_trip(AdminUserCreate{"carol", "bardzo-dlugie-haslo", UserRole::user, std::nullopt},
                     parse_admin_user_create);
    check_round_trip(AdminUserPatch{UserRole::user, std::nullopt, std::optional<std::string>{}, true},
                     parse_admin_user_patch);
    check_round_trip(AdminUserPatch{std::nullopt, "nowe-dlugie-haslo", std::nullopt, std::nullopt},
                     parse_admin_user_patch);
    check_round_trip(EnrollCodeCreate{7, 120}, parse_enroll_code_create);
    check_round_trip(LibraryRootList{{LibraryRoot{1,
                                                  LibraryRootKind::gog,
                                                  "D:\\gog",
                                                  "",
                                                  std::nullopt,
                                                  2,
                                                  std::nullopt,
                                                  5,
                                                  0,
                                                  0,
                                                  {},
                                                  {},
                                                  std::nullopt},
                                      LibraryRoot{2,
                                                  LibraryRootKind::roms,
                                                  "/srv/roms",
                                                  "ROM-y",
                                                  "snes",
                                                  4,
                                                  24,
                                                  3,
                                                  2,
                                                  7,
                                                  {"nes", "snes"},
                                                  {"Dziwny folder"},
                                                  1000}}},
                     parse_library_root_list);
    check_round_trip(LibraryRootCreate{LibraryRootKind::roms, "D:\\roms", "ROM-y", std::nullopt, 2, 24},
                     parse_library_root_create);
    check_round_trip(GogExtrasFolder{R"(D:\extras)"}, parse_gog_extras_folder);
    check_round_trip(GogExtrasFolder{std::nullopt}, parse_gog_extras_folder);
    check_round_trip(AdminBackup{}, parse_admin_backup);
    check_round_trip(AdminUnused{}, parse_admin_unused);
    check_round_trip(AdminUnused{true, 2, 7, {{"Gra", PackageKind::gog_game, "1.0", 7, true}}},
                     parse_admin_unused);
    check_round_trip(AdminBackup{R"(D:\kopie)", true, "folder niedostępny", {{"emustart-1.zip", 5, 7, true}}},
                     parse_admin_backup);
    check_round_trip(GogGameList{{GogGame{"1207664663", "Gra", "56473925498463124", 1234, std::nullopt,
                                          std::nullopt, GogGameState::ingested, std::nullopt},
                                  GogGame{"10", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                                          GogGameState::failed, "blad"}}},
                     parse_gog_game_list);
    check_round_trip(
        GogExtraList{{GogExtraItem{"1207664663", "Wiedzmin 3", "123", "Witcher 3 GOTY Classic Part2",
                                   4'294'967'296, ExtrasClass::game_version, ExtrasDecision::pending, false},
                      GogExtraItem{"10", "", "7", "Manual", 0, ExtrasClass::manual,
                                   ExtrasDecision::exclude_admin, true}}},
        parse_gog_extra_list);
    check_round_trip(GogExtraDecision{true}, parse_gog_extra_decision);
    check_round_trip(GogExtraDecision{false}, parse_gog_extra_decision);
    check_round_trip(
        EnrollCodeCreated{3, "0123456789ABC", 7, 5000, kServerId, kSha,
                          "esn-enroll:?host=emustart.lan&port=8443&code=0123456789ABC&fp=" + kSha},
        parse_enroll_code_created);
    check_round_trip(
        EnrollCodeList{{EnrollCodeInfo{3, 7, 1000, 5000, std::nullopt}, EnrollCodeInfo{4, 7, 1, 2, 2}}},
        parse_enroll_code_list);
    check_round_trip(
        AdminDevicePage{{AdminDevice{1, 7, "alice", "PC", DeviceState::active, 10, 20, std::nullopt}},
                        std::nullopt},
        parse_admin_device_page);
    check_round_trip(SecretStatusList{{SecretStatus{SecretName::github_token, true, std::nullopt},
                                       SecretStatus{SecretName::igdb_client_id, false, std::nullopt}}},
                     parse_secret_status_list);
    check_round_trip(SecretPut{"ghp_wartosc"}, parse_secret_put);
}

TEST_CASE("DTO: panel lokalny odrzuca puste zmiany, zle wartosci i nieznane pola", "[fast][dto][admin]") {
    const auto code = [](const auto& r) {
        REQUIRE_FALSE(r.has_value());
        return r.error().code;
    };
    CHECK(code(parse_admin_user_patch("{}")) == ErrorCode::validation_failed);
    CHECK(code(parse_admin_user_patch(R"({"steam_id64":"123"})")) == ErrorCode::validation_failed);
    CHECK(parse_admin_user_patch(R"({"steam_id64":null})").value().steam_id64 ==
          std::optional<std::optional<std::string>>(std::optional<std::string>{}));
    CHECK(code(parse_admin_user_create(R"({"login":"x","password":"bardzo-dlugie-haslo","role":"user"})")) ==
          ErrorCode::validation_failed);
    CHECK(code(parse_admin_user_create(
              R"({"login":"carol","password":"bardzo-dlugie-haslo","role":"root"})")) ==
          ErrorCode::validation_failed);
    CHECK(code(parse_enroll_code_create(R"({"user_id":7,"ttl_s":601})")) == ErrorCode::validation_failed);
    CHECK(parse_enroll_code_create(R"({"user_id":7})").value().ttl_s == 600);
    for (const char* bad : {R"({"kind":"roms","path":"roms"})", R"({"kind":"roms","path":"D:\\a\\..\\b"})",
                            R"({"kind":"roms","path":"D:\\a:b"})", R"({"kind":"extras","path":"D:\\a"})"}) {
        CHECK(code(parse_library_root_create(bad)) == ErrorCode::validation_failed);
    }
    CHECK(parse_library_root_create(R"({"kind":"gog","path":"\\\\host\\share\\gog"})").has_value());
    for (const char* bad : {R"({})", R"({"path":"extras"})", R"({"path":null,"x":1})"}) {
        CHECK(code(parse_gog_extras_folder(bad)) == ErrorCode::validation_failed);
    }
    CHECK(code(parse_secret_put(R"({"value":""})")) == ErrorCode::validation_failed);
    CHECK(code(parse_secret_put(R"({"value":"a\nb"})")) == ErrorCode::validation_failed);
    CHECK(code(parse_secret_put(R"({"value":"a","extra":1})")) == ErrorCode::validation_failed);
}

TEST_CASE("DTO round-trip: zadania i ustawienia panelu", "[fast][dto][admin]") {
    const Job job{7,
                  ServerJobKind::gc,
                  std::nullopt,
                  ServerJobState::failed,
                  0,
                  8,
                  2000,
                  3,
                  10,
                  "content",
                  JobError{ErrorCode::internal, "dysk"},
                  1000,
                  2000};
    check_round_trip(job, parse_job);
    check_round_trip(JobPage{{job, Job{8, ServerJobKind::rom_index, "checksums", ServerJobState::queued, -1,
                                       0, std::nullopt, 0, 0, std::nullopt, std::nullopt, 1, 1}},
                             std::nullopt},
                     parse_job_page);
    check_round_trip(JobCreate{ServerJobKind::gc, std::nullopt}, parse_job_create);
    check_round_trip(JobCreate{ServerJobKind::media_fetch, "123"}, parse_job_create);
    check_round_trip(SettingsView{{{"gog.check_interval", 3}}, {{"gog.check_interval", 7}}},
                     parse_settings_view);
    SettingsPatch patch;
    patch.changes["library.tombstone_days"] = 30;
    patch.changes["gog.check_interval"] = std::nullopt;
    check_round_trip(patch, parse_settings_patch);
}

TEST_CASE("DTO: ustawienia spoza listy i zakresu, zly cel zadania", "[fast][dto][admin]") {
    const auto code = [](const auto& r) {
        REQUIRE_FALSE(r.has_value());
        return r.error().code;
    };
    CHECK(code(parse_settings_patch(R"({"gog.check_interval":31})")) == ErrorCode::validation_failed);
    CHECK(code(parse_settings_patch(R"({"public.enabled":1})")) == ErrorCode::validation_failed);  // T-62
    CHECK(code(parse_settings_patch("{}")) == ErrorCode::validation_failed);
    CHECK(code(parse_job_create(R"({"kind":"gc","target":"../x"})")) == ErrorCode::validation_failed);
    CHECK(code(parse_job_create(R"({"kind":"nieznany"})")) == ErrorCode::validation_failed);
    CHECK(setting_spec("library.tombstone_days")->def == 90);
    CHECK(setting_spec("server.id") == nullptr);
    for (const SettingSpec& spec : kSettings) {  // 5d-9: panel i es-admin-cli pokazują jednostkę i opis
        CHECK_FALSE(spec.unit.empty());
        CHECK_FALSE(spec.text.empty());
    }
    CHECK(setting_spec("gog.check_interval")->unit == "dni");
    CHECK(setting_spec("gog.library_refresh_interval")->unit == "godziny");
}
