// es-admin w konsoli: polecenia → żądania panelu, hasła i sekrety poza argumentami i wyjściem.
#include "es/admin/cli.hpp"
#include "es/api/dto.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <vector>

using namespace es::admin;
namespace api = es::api;
namespace bhttp = boost::beast::http;

namespace {

const std::string kHaslo = "bardzo-dlugie-haslo";       // skipcq: SCT-A000
const std::string kSekret = "ghp_wartosc_sekretu_xyz";  // skipcq: SCT-A000

struct Harness {
    std::ostringstream out;
    std::ostringstream err;
    std::optional<std::string> secret_input;
    std::vector<Request> sent;
    Response reply{bhttp::status::ok, 11};
    bool server_up = true;
    Io io{out, err, [this](std::string_view, bool) { return secret_input; }};

    int run(const std::vector<std::string>& args) {
        const Connect connect = [this](const Options&) -> std::expected<Send, std::string> {
            if (!server_up) {
                return std::unexpected(std::string("serwer nie nasłuchuje"));
            }
            return Send([this](Request req) -> std::expected<Response, std::string> {
                sent.push_back(std::move(req));
                return reply;
            });
        };
        return es::admin::run(args, connect, io);
    }

    void respond(bhttp::status status, std::string body) {
        reply = Response{status, 11};
        reply.body() = std::move(body);
    }
};

}  // namespace

TEST_CASE("es-admin: users add czyta haslo z konsoli, nie z argumentow, i go nie wypisuje", "[fast][cli]") {
    Harness h;
    h.secret_input = kHaslo;
    h.respond(bhttp::status::created, api::to_json(api::AdminUser{1, "root", api::UserRole::admin,
                                                                  std::nullopt, 1000, std::nullopt, 0}));
    REQUIRE(h.run({"users", "add", "root", "--role", "admin"}) == kOk);
    REQUIRE(h.sent.size() == 1);
    CHECK(h.sent[0].method() == bhttp::verb::post);
    CHECK(h.sent[0].target() == "/api/v1/admin/users");
    const auto body = api::parse_admin_user_create(h.sent[0].body()).value();
    CHECK(body.login == "root");
    CHECK(body.role == api::UserRole::admin);
    CHECK(body.password == kHaslo);
    CHECK(h.out.str().find("root") != std::string::npos);
    CHECK(h.out.str().find(kHaslo) == std::string::npos);

    Harness mismatch;  // różne hasła / przerwanie → bez żądania
    CHECK(mismatch.run({"users", "add", "root", "--role", "admin"}) == kUsage);
    CHECK(mismatch.sent.empty());
}

TEST_CASE("es-admin: users set, delete i zle argumenty", "[fast][cli]") {
    Harness h;
    h.respond(bhttp::status::ok,
              api::to_json(api::AdminUser{5, "alice", api::UserRole::user, std::nullopt, 1000, 2000, 1}));
    REQUIRE(h.run({"users", "set", "5", "--disable", "--no-steam"}) == kOk);
    CHECK(h.sent[0].method() == bhttp::verb::patch);
    CHECK(h.sent[0].target() == "/api/v1/admin/users/5");
    const auto patch = api::parse_admin_user_patch(h.sent[0].body()).value();
    CHECK(patch.disabled == true);
    CHECK(patch.steam_id64 == std::optional<std::optional<std::string>>(std::optional<std::string>{}));

    CHECK(h.run({"users", "set", "5"}) == kUsage);
    CHECK(h.run({"users", "set", "5", "--disable", "--enable"}) == kUsage);
    CHECK(h.run({"users", "set", "x", "--disable"}) == kUsage);
    CHECK(h.run({"users", "add", "root"}) == kUsage);  // bez --role
    CHECK(h.run({"users", "list", "nadmiar"}) == kUsage);
    CHECK(h.run({"nieznane"}) == kUsage);
    CHECK(h.run({}) == kUsage);
    CHECK(h.sent.size() == 1);

    h.respond(bhttp::status::no_content, {});
    REQUIRE(h.run({"users", "delete", "5"}) == kOk);
    CHECK(h.sent.back().method() == bhttp::verb::delete_);
    CHECK(h.sent.back().target() == "/api/v1/admin/users/5");
}

TEST_CASE("es-admin: kod rejestracji, zgloszenia i urzadzenia", "[fast][cli]") {
    Harness h;
    h.respond(bhttp::status::created, api::to_json(api::EnrollCodeCreated{
                                          3, "0123456789ABC", 7, 5000, std::string(32, 'a'),
                                          std::string(64, 'b'), "esn-enroll:?host=h&port=1&code=X&fp=Y"}));
    REQUIRE(h.run({"codes", "create", "7", "--ttl", "120"}) == kOk);
    CHECK(h.sent[0].body() == api::to_json(api::EnrollCodeCreate{7, 120}));
    CHECK(h.out.str().find("0123456789ABC") != std::string::npos);
    CHECK(h.out.str().find("esn-enroll:?") != std::string::npos);
    CHECK(h.run({"codes", "create", "7", "--ttl", "30"}) == kUsage);

    h.respond(bhttp::status::no_content, {});
    REQUIRE(h.run({"requests", "approve", "9"}) == kOk);
    CHECK(h.sent.back().target() == "/api/v1/admin/enroll-requests/9/decision");
    CHECK(api::parse_enroll_decision(h.sent.back().body()).value().allow);
    REQUIRE(h.run({"requests", "deny", "9"}) == kOk);
    CHECK_FALSE(api::parse_enroll_decision(h.sent.back().body()).value().allow);

    h.respond(bhttp::status::ok, api::to_json(api::AdminDevicePage{
                                     {api::AdminDevice{1, 3, "alice", "Laptop", api::DeviceState::active, 10,
                                                       std::nullopt, std::nullopt}},
                                     std::nullopt}));
    REQUIRE(h.run({"devices", "list", "--user", "3", "--state", "active"}) == kOk);
    CHECK(h.sent.back().target() == "/api/v1/admin/devices?user_id=3&state=active");
    CHECK(h.out.str().find("Laptop") != std::string::npos);
    CHECK(h.run({"devices", "list", "--state", "zly"}) == kUsage);
}

TEST_CASE("es-admin: sekret tylko z konsoli, nigdy na wyjsciu", "[fast][cli]") {
    Harness h;
    h.secret_input = kSekret;
    h.respond(bhttp::status::no_content, {});
    REQUIRE(h.run({"secrets", "set", "github_token"}) == kOk);
    CHECK(h.sent[0].method() == bhttp::verb::put);
    CHECK(h.sent[0].target() == "/api/v1/admin/secrets/github_token");
    CHECK(api::parse_secret_put(h.sent[0].body()).value().value == kSekret);
    CHECK(h.out.str().find(kSekret) == std::string::npos);
    CHECK(h.err.str().find(kSekret) == std::string::npos);
    CHECK(h.run({"secrets", "set", "gog_token"}) == kUsage);
}

TEST_CASE("es-admin: blad serwera, brak serwera i surowy JSON", "[fast][cli]") {
    Harness h;
    h.respond(bhttp::status::conflict,
              api::to_json(api::make_problem(api::ErrorCode::conflict, "ostatni administrator")));
    CHECK(h.run({"users", "delete", "1"}) == kServerError);
    CHECK(h.err.str().find("409") != std::string::npos);
    CHECK(h.err.str().find("conflict") != std::string::npos);

    Harness down;
    down.server_up = false;
    CHECK(down.run({"users", "list"}) == kNoServer);

    Harness raw;
    raw.respond(bhttp::status::ok, R"({"items":[],"next_cursor":null})");
    REQUIRE(raw.run({"--json", "users", "list"}) == kOk);
    CHECK(raw.out.str() == "{\"items\":[],\"next_cursor\":null}\n");
}

TEST_CASE("es-admin: zadania i ustawienia", "[fast][cli]") {
    Harness h;
    h.respond(bhttp::status::accepted,
              api::to_json(api::Job{1, api::ServerJobKind::gc, std::nullopt, api::ServerJobState::queued, 0,
                                    0, 5, 0, 0, std::nullopt, std::nullopt, 5, 5}));
    REQUIRE(h.run({"jobs", "run", "gc"}) == kOk);
    CHECK(h.sent.back().target() == "/api/v1/admin/jobs");
    CHECK(api::parse_job_create(h.sent.back().body()).value().kind == api::ServerJobKind::gc);
    REQUIRE(h.run({"jobs", "pause", "1"}) == kOk);
    CHECK(h.sent.back().target() == "/api/v1/admin/jobs/1/pause");
    CHECK(h.sent.back().body().empty());
    REQUIRE(h.run({"jobs", "list", "--state", "failed", "--kind", "gc"}) == kOk);
    CHECK(h.sent.back().target() == "/api/v1/admin/jobs?state=failed&kind=gc");
    CHECK(h.run({"jobs", "run", "nieznany"}) == kUsage);
    CHECK(h.run({"jobs", "stop", "1"}) == kUsage);

    h.respond(bhttp::status::ok,
              api::to_json(api::SettingsView{{{"gog.check_interval", 3}}, {{"gog.check_interval", 7}}}));
    REQUIRE(h.run({"settings", "set", "gog.check_interval", "default"}) == kOk);
    CHECK(h.sent.back().method() == bhttp::verb::patch);
    CHECK(h.sent.back().body() == R"({"gog.check_interval":null})");
    CHECK(h.out.str().find("(zmienione)") != std::string::npos);
    CHECK(h.run({"settings", "set", "gog.check_interval", "99"}) == kUsage);
    CHECK(h.run({"settings", "set", "public.enabled", "1"}) == kUsage);
}
