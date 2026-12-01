// Rejestracja urządzenia i sesja klienta przeciw prawdziwemu es-server w procesie testu (ADR 0006, ADR 0014).
#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/srv/admin_ipc/pipe.hpp"
#include "es/srv/main/server.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>
#include <string>

using namespace es::cli;
namespace api = es::api;
namespace net = es::net;
namespace ipc = es::srv::admin_ipc;
namespace bhttp = boost::beast::http;

namespace {

const std::string kHaslo = "bardzo-dlugie-haslo";  // skipcq: SCT-A000

struct Dir {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("es_cli_app_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Serwer z panelem na unikalnym pipe; konto `alice` założone przez panel.
struct Fixture {
    Dir dir;
    std::wstring pipe = LR"(\\.\pipe\es-cli-test-)" + std::to_wstring(std::random_device{}());
    std::unique_ptr<es::srv::main::Server> server;
    std::optional<ipc::PipeClient> admin;

    Fixture() {
        es::srv::main::ServerConfig cfg;
        cfg.data_dir = dir.path / "server";
        cfg.hosts = {"127.0.0.1"};
        cfg.private_listeners = {{"127.0.0.1", 0}};
        es::srv::main::ServerOptions o;
        o.test_hashing = true;
        o.admin_pipe = pipe;
        o.admin_console_session = ipc::current_process_session;
        server = std::move(es::srv::main::Server::start(cfg, o).value());
        admin.emplace(
            ipc::PipeClient::connect(pipe, ipc::current_process_image(), std::chrono::seconds(5)).value());
        REQUIRE(call(bhttp::verb::post, "users",
                     R"({"login":"alice","password":")" + kHaslo + R"(","role":"user"})")
                    .result() == bhttp::status::created);
    }

    ipc::Response call(bhttp::verb verb, const std::string& path, const std::string& body = {}) {
        ipc::Request req{verb, "/api/v1/admin/" + path, 11};
        if (!body.empty()) {
            req.set(bhttp::field::content_type, "application/json");
            req.body() = body;
        }
        req.prepare_payload();
        return admin->send(req).value();
    }

    api::EnrollCodeCreated code() {
        return api::parse_enroll_code_created(
                   call(bhttp::verb::post, "enroll-codes", R"({"user_id":1})").body())
            .value();
    }

    [[nodiscard]] std::uint16_t port() const { return server->bound().front().port(); }
};

net::HttpsOptions quick() {
    net::HttpsOptions o;
    o.sleep = [](std::chrono::milliseconds) {};
    return o;
}

}  // namespace

TEST_CASE("Klient: enroll_uri z panelu - host, port, kod i pin", "[fast][client]") {
    const auto t = app::parse_enroll_uri("esn-enroll:?host=emustart.lan&port=8443&code=0123456789ABC&fp=" +
                                         std::string(64, 'a'));
    REQUIRE(t.has_value());
    CHECK(t->host == "emustart.lan");
    CHECK(t->endpoints == std::vector<infra::ServerEndpoint>{{"emustart.lan", 8443}});
    CHECK(t->code == "0123456789ABC");
    CHECK(t->spki_sha256 == std::string(64, 'a'));
    CHECK_FALSE(app::parse_enroll_uri("https://emustart.lan/?code=x").has_value());
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=8443&code=X").has_value());  // bez pinu
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=0&fp=" + std::string(64, 'a')).has_value());
    CHECK_FALSE(app::parse_enroll_uri("esn-enroll:?host=h&port=1&fp=" + std::string(64, 'A')).has_value());
    CHECK_FALSE(
        app::parse_enroll_uri("esn-enroll:?host=h&port=1&evil=1&fp=" + std::string(64, 'a')).has_value());
}

TEST_CASE("Klient: rejestracja kodem, device.bin, sesja i zadanie z tokenem", "[fast][client]") {
    Fixture f;
    const auto created = f.code();
    auto target = app::parse_enroll_uri(created.enroll_uri).value();
    target.endpoints.front().port = f.port();
    REQUIRE(target.spki_sha256 == f.server->spki_sha256());

    app::EnrollOptions o;
    o.http = quick();
    const auto id = app::enroll(target, {"alice", kHaslo, "Laptop"}, o);
    REQUIRE(id.has_value());
    CHECK(id->server_id == f.server->server_id());
    CHECK(id->device_token.starts_with("esd_"));

    // Tożsamość przechodzi przez device.bin bez zmian.
    const auto root = infra::ClientRoot::open(f.dir.path / "klient").value();
    REQUIRE(infra::save_device(root.device_file(), *id).has_value());
    app::Session session(infra::load_device(root.device_file()).value(), quick());
    const auto res = session.send({bhttp::verb::get, "/api/v1/library", {}, std::nullopt});
    REQUIRE(res.has_value());
    CHECK(res->result() == bhttp::status::ok);

    // Ten sam kod drugi raz nie działa.
    CHECK(app::enroll(target, {"alice", kHaslo, "Drugi"}, o).error().code == app::ClientErrc::rejected);
}

TEST_CASE("Klient: zgloszenie bez kodu zatwierdzone w panelu, odrzucone i zle haslo", "[fast][client]") {
    Fixture f;
    const auto created = f.code();  // tylko po pin i adres
    auto target = app::parse_enroll_uri(created.enroll_uri).value();
    target.endpoints.front().port = f.port();
    target.code.reset();

    app::EnrollOptions o;
    o.http = quick();
    o.sleep = [&f](std::chrono::seconds) {  // administrator decyduje, gdy klient czeka
        const auto list =
            api::parse_enroll_request_list(f.call(bhttp::verb::get, "enroll-requests").body()).value();
        if (!list.items.empty()) {
            REQUIRE(f.call(bhttp::verb::post,
                           "enroll-requests/" + std::to_string(list.items[0].id) + "/decision",
                           R"({"allow":true})")
                        .result() == bhttp::status::no_content);
        }
    };
    const auto approved = app::enroll(target, {"alice", kHaslo, "Telewizor"}, o);
    REQUIRE(approved.has_value());
    CHECK(approved->device_token.starts_with("esd_"));

    o.sleep = [&f](std::chrono::seconds) {
        const auto list =
            api::parse_enroll_request_list(f.call(bhttp::verb::get, "enroll-requests").body()).value();
        if (!list.items.empty()) {
            (void)f.call(bhttp::verb::post,
                         "enroll-requests/" + std::to_string(list.items[0].id) + "/decision",
                         R"({"allow":false})");
        }
    };
    CHECK(app::enroll(target, {"alice", kHaslo, "Konsola"}, o).error().code == app::ClientErrc::denied);
    CHECK(app::enroll(target, {"alice", "zle-haslo-zle-haslo", "X"}, o).error().code ==
          app::ClientErrc::rejected);

    auto wrong_pin = target;
    wrong_pin.spki_sha256 = std::string(64, 'c');
    CHECK(app::enroll(wrong_pin, {"alice", kHaslo, "X"}, o).error().code == app::ClientErrc::pin_mismatch);
}

TEST_CASE("Klient: sesja odnawia token przed koncem godziny i po uniewaznieniu urzadzenia przestaje dzialac",
          "[fast][client]") {
    Fixture f;
    auto target = app::parse_enroll_uri(f.code().enroll_uri).value();
    target.endpoints.front().port = f.port();
    app::EnrollOptions o;
    o.http = quick();
    const auto id = app::enroll(target, {"alice", kHaslo, "Laptop"}, o).value();

    auto now = std::chrono::steady_clock::now();
    app::Session session(id, quick(), [&now] { return now; });
    const std::string first = session.access_token().value();
    CHECK(session.access_token().value() == first);  // z pamięci
    now += std::chrono::minutes(59) + std::chrono::seconds(1);
    const std::string second = session.access_token().value();
    CHECK(second != first);

    REQUIRE(f.call(bhttp::verb::delete_, "devices/" + std::to_string(id.device_id)).result() ==
            bhttp::status::no_content);
    const auto after = session.send({bhttp::verb::get, "/api/v1/library", {}, std::nullopt});
    REQUIRE_FALSE(after.has_value());
    CHECK(after.error().code == app::ClientErrc::rejected);
}
