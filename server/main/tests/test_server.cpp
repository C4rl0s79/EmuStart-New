// Złożenie es-server: dane w katalogu serwera, stały server_id i pin, /info przez TLS, zadania w tle.
#include "es/api/dto.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/main/server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

using namespace es::srv::main;
namespace infra = es::srv::infra;
namespace asio = boost::asio;
namespace beast = boost::beast;
namespace bhttp = beast::http;

namespace {

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_server_test_" + std::to_string(std::random_device{}()));
    Dir() = default;
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ServerConfig config_for(const Dir& dir) {
    ServerConfig c;
    c.data_dir = dir.path;
    c.name = "Test";
    c.hosts = {"127.0.0.1", "localhost"};
    c.private_listeners = {{"127.0.0.1", 0}};
    return c;
}

ServerOptions fast() {
    ServerOptions o;
    o.test_hashing = true;
    o.job_tick = std::chrono::milliseconds(20);
    return o;
}

std::string get_info(const asio::ip::tcp::endpoint& ep) {
    asio::io_context ioc;
    asio::ssl::context ctx(asio::ssl::context::tls_client);
    ctx.set_verify_mode(asio::ssl::verify_none);  // pin sprawdzają testy TLS; tu chodzi o złożenie
    beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(5));
    beast::get_lowest_layer(stream).connect(ep);
    stream.handshake(asio::ssl::stream_base::client);
    bhttp::request<bhttp::string_body> req{bhttp::verb::get, "/api/v1/info", 11};
    req.set(bhttp::field::host, "127.0.0.1");
    bhttp::write(stream, req);
    beast::flat_buffer buf;
    bhttp::response<bhttp::string_body> res;
    bhttp::read(stream, buf, res);
    REQUIRE(res.result() == bhttp::status::ok);
    return res.body();
}

}  // namespace

TEST_CASE("Serwer: start na pustym katalogu, /info przez TLS, staly server_id i pin po restarcie",
          "[fast][server]") {
    const Dir dir;
    std::string id;
    std::string pin;
    {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
        pin = (*s)->spki_sha256();
        CHECK(id.size() == 32);
        CHECK(std::filesystem::exists(dir.path / "server.sqlite"));
        CHECK(std::filesystem::exists(dir.path / "secrets.bin"));
        CHECK(std::filesystem::exists(dir.path / "tls" / "cert.pem"));
        const auto info = es::api::parse_server_info(get_info((*s)->bound().at(0))).value();
        CHECK(info.server_id == id);
        CHECK(info.name == "Test");
        CHECK(info.spki_sha256 == pin);
        (*s)->stop();
    }
    auto again = Server::start(config_for(dir), fast());
    REQUIRE(again.has_value());
    CHECK((*again)->server_id() == id);
    CHECK((*again)->spki_sha256() == pin);
}

TEST_CASE("Serwer: przerwane zadanie wraca do kolejki, watek w tle wykonuje gc i konczy sie przy stop",
          "[fast][server]") {
    const Dir dir;
    std::filesystem::create_directories(dir.path);
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        REQUIRE(infra::migrate(db, infra::server_migrations()).has_value());
        infra::JobStore jobs(db);
        const auto id = jobs.enqueue(es::api::ServerJobKind::gc, "", 0, 0, 0).value();
        REQUIRE(jobs.claim_due(0).value().has_value());  // „awaria” w trakcie: zostaje running
        CHECK(jobs.find(id).value()->state == es::api::ServerJobState::running);
    }
    auto s = Server::start(config_for(dir), fast());
    REQUIRE(s.has_value());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((*s)->job_steps() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK((*s)->job_steps() >= 1);
    (*s)->stop();
    (*s)->stop();  // idempotentne

    auto db = infra::Database::open(dir.path / "server.sqlite").value();
    auto st = db.prepare("SELECT COUNT(*) FROM jobs WHERE kind = 'gc' AND state = 'completed'");
    REQUIRE(st.has_value());
    REQUIRE(st->step().value());
    CHECK(st->column_int(0) >= 1);
}

TEST_CASE("Serwer: zly katalog danych to blad startu, nie wyjatek", "[fast][server]") {
    const Dir dir;
    std::filesystem::create_directories(dir.path);
    {
        std::ofstream(dir.path / "plik") << "x";
    }
    ServerConfig c = config_for(dir);
    c.data_dir = dir.path / "plik";  // plik zamiast katalogu
    const auto s = Server::start(c, fast());
    REQUIRE_FALSE(s.has_value());
    CHECK_FALSE(s.error().empty());
}
