// Klient HTTPS (ADR 0006, ADR 0007, R3-11): pin SPKI w handshake, lista adresów, ponowienia, limity.
#include "es/common/diag.hpp"
#include "es/net/https_client.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/secret_store.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace es::net;
namespace asio = boost::asio;
namespace ssl = asio::ssl;
namespace beast = boost::beast;
namespace bhttp = beast::http;
using tcp = asio::ip::tcp;

namespace {

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_net_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

es::srv::infra::TlsMaterial material(const Dir& dir) {
    auto secrets = es::srv::infra::SecretStore::open(dir.path / "secrets.bin").value();
    es::srv::infra::CertStore certs(dir.path / "tls", secrets);
    return certs.load_or_create({{"localhost"}, {"127.0.0.1"}}).value();
}

// Serwer TLS obsługujący `connections` połączeń po kolei: zapisuje, czy dotarły bajty aplikacyjne i nagłówek
// `Authorization`, odpowiada `body`; `respond` = false: odbiera żądanie i milczy (połączenie otwarte do
// `join`); `pause` > 0: odpowiedź w 6 porcjach z taką przerwą przed każdą.
class TestServer {
public:
    TestServer(const es::srv::infra::TlsMaterial& tls, int connections, std::string body = "ok",
               bool respond = true, std::chrono::milliseconds pause = {})
        : ctx_(ssl::context::tls_server),
          acceptor_(ioc_, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)) {
        ctx_.use_certificate_chain(asio::buffer(tls.cert_pem));
        const std::string key(tls.key_pem.reveal());
        ctx_.use_private_key(asio::buffer(key), ssl::context::pem);
        thread_ = std::thread([this, connections, respond, pause, body = std::move(body)] {
            for (int i = 0; i < connections; ++i) {
                beast::ssl_stream<tcp::socket> stream(ioc_, ctx_);
                boost::system::error_code ec;
                acceptor_.accept(stream.next_layer(), ec);
                if (ec) {
                    return;
                }
                stream.handshake(ssl::stream_base::server, ec);
                if (ec) {
                    ++handshake_failures;
                    continue;
                }
                beast::flat_buffer buf;
                bhttp::request<bhttp::string_body> req;
                bhttp::read(stream, buf, req, ec);
                if (ec) {
                    continue;
                }
                ++requests;
                authorization = std::string(req[bhttp::field::authorization]);
                if (drop > 0) {  // zerwane bez odpowiedzi
                    --drop;
                    continue;
                }
                if (!respond) {
                    held_.push_back(std::move(stream));
                    continue;
                }
                bhttp::response<bhttp::string_body> res{bhttp::status::ok, 11};
                res.body() = body;
                res.prepare_payload();
                if (pause.count() > 0) {
                    std::ostringstream text;
                    text << res;
                    const std::string all = text.str();
                    const std::size_t part = all.size() / 6 + 1;
                    for (std::size_t at = 0; at < all.size() && !ec; at += part) {
                        std::this_thread::sleep_for(pause);
                        asio::write(stream, asio::buffer(all.substr(at, part)), ec);
                    }
                } else {
                    bhttp::write(stream, res, ec);
                }
                stream.shutdown(ec);
            }
        });
    }
    TestServer(const TestServer&) = delete;
    TestServer& operator=(const TestServer&) = delete;
    ~TestServer() { join(); }
    // Czeka na obsłużenie zadanej liczby połączeń (albo zamknięcie nasłuchu); potem liczniki są ostateczne.
    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
        boost::system::error_code ec;
        acceptor_.close(ec);
        held_.clear();
    }
    [[nodiscard]] Endpoint endpoint() const { return {"127.0.0.1", acceptor_.local_endpoint().port()}; }

    std::atomic<int> requests{0};
    std::atomic<int> handshake_failures{0};
    std::atomic<int> drop{0};
    std::string authorization;

private:
    asio::io_context ioc_;
    ssl::context ctx_;
    tcp::acceptor acceptor_;
    std::vector<beast::ssl_stream<tcp::socket>> held_;
    std::thread thread_;
};

// Port, na którym na pewno nikt nie słucha (zajęty i zwolniony).
std::uint16_t closed_port() {
    asio::io_context ioc;
    tcp::acceptor a(ioc, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
    return a.local_endpoint().port();
}

HttpsOptions quick() {
    HttpsOptions o;
    o.timeout = std::chrono::seconds(5);
    o.sleep = [](std::chrono::milliseconds) {};
    return o;
}

Request get_with_token() {
    return Request{bhttp::verb::get, "/api/v1/info", {}, std::string("esa_tajny_token")};  // skipcq: SCT-A000
}

}  // namespace

TEST_CASE("es_net: przypiety klucz serwera - odpowiedz i naglowek Authorization", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    TestServer server(tls, 1);
    HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
    const auto res = client.send(get_with_token());
    REQUIRE(res.has_value());
    CHECK(res->result() == bhttp::status::ok);
    CHECK(res->body() == "ok");
    CHECK(server.authorization == "Bearer esa_tajny_token");
}

TEST_CASE("es_net 7-18: diagnostyka zapisuje zapytanie bez tokenu", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    TestServer server(tls, 1);
    HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
    std::vector<std::string> got;
    {
        const es::common::diag::Session session([&](std::string_view s) { got.emplace_back(s); });
        REQUIRE(client.send(get_with_token()).has_value());
    }
    REQUIRE(got.size() == 1);
    CHECK(got[0].starts_with("serwer GET /"));
    CHECK(got[0].find(": 200, 2 B w ") != std::string::npos);
    CHECK(got[0].find("tajny") == std::string::npos);
}

TEST_CASE("es_net R3-11: inny klucz serwera - blad pinu, zadne dane aplikacji nie wychodza", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    TestServer server(tls, 2);
    HttpsClient client({server.endpoint(), server.endpoint()}, std::string(64, 'a'), "127.0.0.1", quick());
    const auto res = client.send(get_with_token());
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == NetErrc::pin_mismatch);
    server.join();  // każdy adres raz, bez ponownych rund
    CHECK(server.handshake_failures == 2);
    CHECK(server.requests == 0);  // ani żądanie, ani nagłówek Authorization nie dotarły
    CHECK(server.authorization.empty());
}

TEST_CASE("es_net 6b-16: cudze urzadzenie pod adresem domowym nie blokuje nastepnego adresu", "[fast][net]") {
    const Dir dir;
    const Dir other;
    const auto tls = material(dir);
    TestServer stranger(material(other), 1);
    TestServer server(tls, 1);
    HttpsClient client({stranger.endpoint(), server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
    REQUIRE(client.send(get_with_token()).has_value());
    stranger.join();
    CHECK(stranger.requests == 0);
    CHECK(client.preferred() == server.endpoint());
}

TEST_CASE("es_net 6b-16: adres za tunelem wymaga zaufanego certyfikatu na swoja nazwe", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);  // certyfikat na `localhost`
    const auto send = [&](const std::string& name, const std::string& ca) {
        TestServer server(tls, 1);
        HttpsOptions o = quick();
        o.extra_ca_pem = ca;
        o.resolve = [](const std::string&, std::uint16_t port) {
            return std::vector<tcp::endpoint>{{asio::ip::make_address("127.0.0.1"), port}};
        };
        // Pin celowo zły: przy `ca` nie bierze udziału.
        HttpsClient client({{name, server.endpoint().port, true}}, std::string(64, 'a'), "127.0.0.1", o);
        auto res = client.send(get_with_token());
        server.join();
        CHECK(server.requests == (res ? 1 : 0));
        return res;
    };
    CHECK(send("localhost", tls.cert_pem).has_value());
    CHECK(send("localhost", {}).error().code == NetErrc::tls);                  // nieznane CA
    CHECK(send("gry.example.org", tls.cert_pem).error().code == NetErrc::tls);  // cudza nazwa
}

TEST_CASE("es_net: niedostepny pierwszy adres - nastepny z listy, potem zapamietany", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    TestServer server(tls, 2);
    const Endpoint dead{"127.0.0.1", closed_port()};
    HttpsClient client({dead, server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
    REQUIRE(client.send(get_with_token()).has_value());
    CHECK(client.preferred() == server.endpoint());
    REQUIRE(client.send(get_with_token()).has_value());  // od razu właściwy adres
    CHECK(server.requests == 2);
}

TEST_CASE("es_net: wszystkie adresy niedostepne - ponowienia z rosnacym opoznieniem", "[fast][net]") {
    std::vector<std::chrono::milliseconds> waits;
    HttpsOptions o = quick();
    o.sleep = [&waits](std::chrono::milliseconds d) { waits.push_back(d); };
    HttpsClient client({{"127.0.0.1", closed_port()}}, std::string(64, 'a'), "127.0.0.1", o);
    const auto res = client.send(get_with_token());
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == NetErrc::unreachable);
    CHECK(waits == std::vector<std::chrono::milliseconds>{std::chrono::milliseconds(500),
                                                          std::chrono::milliseconds(1000)});
}

TEST_CASE("es_net: odpowiedz ponad limit", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    TestServer server(tls, 1, std::string(2000, 'x'));
    HttpsOptions o = quick();
    o.max_response_bytes = 1000;
    HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", o);
    const auto res = client.send(get_with_token());
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == NetErrc::too_large);
}

TEST_CASE("es_net 5d-24: wolna odpowiedz dluzsza niz limit czasu, ale bez ciszy - bez bledu", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    const std::string body(6000, 'x');
    TestServer server(tls, 1, body, true, std::chrono::milliseconds(400));  // razem 2,4 s
    HttpsOptions o = quick();
    o.timeout = std::chrono::milliseconds(1500);
    o.rounds = 1;
    HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", o);
    const auto res = client.send(get_with_token());
    REQUIRE(res.has_value());
    CHECK(res->body() == body);
}

TEST_CASE("es_net przeglad #2 NET-001: brak odpowiedzi po wyslaniu - GET ponawiany, POST nie",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    std::vector<std::chrono::milliseconds> waits;
    HttpsOptions o = quick();
    o.timeout = std::chrono::milliseconds(300);
    o.sleep = [&waits](std::chrono::milliseconds d) { waits.push_back(d); };
    {
        TestServer server(tls, 3, "ok", false);
        HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", o);
        const auto res = client.send(get_with_token());
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == NetErrc::timeout);
        server.join();
        CHECK(server.requests == 3);  // trzy rundy
        CHECK(waits.size() == 2);
    }
    waits.clear();
    {
        TestServer server(tls, 1, "ok", false);
        HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", o);
        const auto res =
            client.send(Request{bhttp::verb::post, "/api/v1/devices/enroll/poll", "{}", std::nullopt});
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == NetErrc::timeout);
        CHECK(res.error().message.find("mógł przyjąć") != std::string::npos);
        CHECK(waits.empty());  // bez ponowienia
        server.join();
        CHECK(server.requests == 1);
    }
    waits.clear();
    // POST przed wysłaniem (brak połączenia): ponawiany jak dotąd.
    HttpsClient dead({{"127.0.0.1", closed_port()}}, tls.spki_sha256, "127.0.0.1", o);
    // Windows przy zamkniętym porcie ponawia SYN, więc przy krótkim limicie wychodzi timeout zamiast odmowy.
    const auto refused = dead.send(Request{bhttp::verb::post, "/x", "{}", std::nullopt});
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().message.find("mógł przyjąć") == std::string::npos);
    CHECK(waits.size() == 2);
}

TEST_CASE("es_net 8-112: serwer zrywa polaczenie przed odpowiedzia - GET ponawiany, POST nie",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir);
    {
        TestServer server(tls, 2);
        server.drop = 1;
        HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
        CHECK(client.send(get_with_token()).has_value());
        server.join();
        CHECK(server.requests == 2);
    }
    TestServer server(tls, 1);
    server.drop = 1;
    HttpsClient client({server.endpoint()}, tls.spki_sha256, "127.0.0.1", quick());
    const auto res = client.send(Request{bhttp::verb::post, "/x", "{}", std::nullopt});
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == NetErrc::unreachable);
    CHECK(res.error().message.find("mógł przyjąć") != std::string::npos);
    server.join();
    CHECK(server.requests == 1);
}

TEST_CASE("es_net przeglad #2 NET-002/003: DNS z limitem czasu, wyjatek jako blad", "[fast][net]") {
    auto release = std::make_shared<std::atomic<bool>>(false);
    HttpsOptions o = quick();
    o.rounds = 1;
    o.timeout = std::chrono::milliseconds(200);
    o.resolve = [release](const std::string&, std::uint16_t) {
        for (int i = 0; i < 500 && !*release; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));  // zawieszony DNS
        }
        return std::vector<tcp::endpoint>{};
    };
    HttpsClient hung({{"serwer.lan", 443}}, std::string(64, 'a'), "serwer.lan", o);
    const auto start = std::chrono::steady_clock::now();
    const auto res = hung.send(get_with_token());
    *release = true;
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == NetErrc::timeout);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));

    o.resolve = [](const std::string&, std::uint16_t) -> std::vector<tcp::endpoint> {
        throw std::runtime_error("atrapa");
    };
    HttpsClient throws({{"serwer.lan", 443}}, std::string(64, 'a'), "serwer.lan", o);
    const auto err = throws.send(get_with_token());
    REQUIRE_FALSE(err.has_value());
    CHECK(err.error().code == NetErrc::protocol);
    CHECK(err.error().message.find("atrapa") != std::string::npos);
}
