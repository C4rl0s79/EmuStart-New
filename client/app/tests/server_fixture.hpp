#pragma once

// Wspólne dla testów es_cli_app: prawdziwy es-server w procesie testu, panel na unikalnym pipe, konto
// `alice`.
#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/admin_ipc/pipe.hpp"
#include "es/srv/main/server.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <functional>
#include <random>
#include <string>

// Wynik `std::expected` z treścią błędu w logu (CI: samo „false” nie mówi, co padło).
#define REQUIRE_OK(expr)                                                                          \
    do {                                                                                          \
        const auto& require_ok_r = (expr);                                                        \
        INFO(#expr << ": " << (require_ok_r ? std::string("ok") : require_ok_r.error().message)); \
        REQUIRE(require_ok_r.has_value());                                                        \
    } while (false)

namespace es_cli_test {

namespace api = es::api;
namespace net = es::net;
namespace ipc = es::srv::admin_ipc;
namespace bhttp = boost::beast::http;

inline const std::string kHaslo = "bardzo-dlugie-haslo";  // skipcq: SCT-A000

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

    // `public_too`: drugi port, z limitami jak dla urządzeń spoza domu.
    explicit Fixture(std::function<std::int64_t()> now = {}, int media_per_minute = 600,
                     bool public_too = false, std::size_t public_per_second = 10) {
        es::srv::main::ServerConfig cfg;
        cfg.data_dir = dir.path / "server";
        cfg.hosts = {"127.0.0.1"};
        cfg.private_listeners = {{"127.0.0.1", 0}};
        if (public_too) {
            cfg.public_listener = {"127.0.0.1", 0};
        }
        es::srv::main::ServerOptions o;
        o.test_hashing = true;
        o.internet = false;
        o.media_per_minute = media_per_minute;
        o.public_requests_per_second = public_per_second;
        o.schedule_maintenance = false;  // fikstura pisze do magazynu poza zadaniami (5c-31)
        o.now = std::move(now);          // puste = zegar systemowy
        o.admin_pipe = pipe;
        o.admin_console_session = ipc::current_process_session;
        auto started = es::srv::main::Server::start(cfg, o);
        INFO("start serwera: " << (started ? std::string("ok") : started.error()));
        REQUIRE(started.has_value());
        server = std::move(*started);
        auto client = ipc::PipeClient::connect(pipe, ipc::current_process_image(), std::chrono::seconds(5));
        INFO("pipe panelu: " << (client ? std::string("ok") : client.error().message));
        REQUIRE(client.has_value());
        admin.emplace(std::move(*client));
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
        auto res = admin->send(req);
        INFO("panel: " << (res ? std::string("ok") : res.error().message));
        REQUIRE(res.has_value());
        return std::move(*res);
    }

    api::EnrollCodeCreated code() {
        return api::parse_enroll_code_created(
                   call(bhttp::verb::post, "enroll-codes", R"({"user_id":1})").body())
            .value();
    }

    [[nodiscard]] std::uint16_t port() const { return server->bound().front().port(); }
};

// Drugie połączenie z bazą działającego serwera (publikacja wersji, gry). Dłuższe czekanie na blokadę niż w
// produkcji (5 s): na wolnym runnerze CI z ASan serwer trzymał blokadę zapisu dłużej („database is locked”).
inline es::db::Database open_server_db(Fixture& f) {
    auto opened = es::db::Database::open(f.dir.path / "server" / "server.sqlite");
    INFO("baza serwera: " << (opened ? std::string("ok") : opened.error().message));
    REQUIRE(opened.has_value());
    REQUIRE(opened->query_text("PRAGMA busy_timeout = 60000").has_value());
    return std::move(*opened);
}

inline net::HttpsOptions quick() {
    net::HttpsOptions o;
    o.sleep = [](std::chrono::milliseconds) {};
    return o;
}

// Zarejestrowane urządzenie `alice` (kod z panelu) jako gotowa tożsamość klienta.
inline es::cli::infra::DeviceIdentity enrolled(Fixture& f) {
    auto target = es::cli::app::parse_enroll_uri(f.code().enroll_uri).value();
    target.endpoints.front().port = f.port();
    es::cli::app::EnrollOptions o;
    o.http = quick();
    return es::cli::app::enroll(target, {"alice", kHaslo, "Laptop"}, o).value();
}

}  // namespace es_cli_test
