// Klient HTTPS do usług zewnętrznych (5a-1; ADR 0001 „Sieć wychodząca”, T-52, R5-02): allowlista, kontrola
// adresów po DNS, przekierowania, weryfikacja certyfikatu i nazwy, limity. Atrapa słucha na 127.0.0.1, a
// nazwy
// `*.test.example` rozwiązuje funkcja testu; loopback jest wpuszczany tylko tam, gdzie test tego chce.
#include "es/net/events_client.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/secret_store.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <tuple>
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
        std::filesystem::temp_directory_path() / ("es_pub_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

es::srv::infra::TlsMaterial material(const Dir& dir, const std::string& sub, std::vector<std::string> names) {
    auto secrets = es::srv::infra::SecretStore::open(dir.path / (sub + ".bin")).value();
    es::srv::infra::CertStore certs(dir.path / sub, secrets);
    return certs.load_or_create({std::move(names), {}}).value();
}

using Handler = std::function<bhttp::response<bhttp::string_body>(const bhttp::request<bhttp::string_body>&)>;

// Serwer TLS: każde połączenie we własnym wątku, odpowiedź z `handler`; liczy żądania i największą liczbę
// równoczesnych połączeń, zapamiętuje nagłówki `Host` i `Authorization` każdego żądania.
class FakeServer {
public:
    FakeServer(const es::srv::infra::TlsMaterial& tls, Handler handler,
               std::chrono::milliseconds delay = std::chrono::milliseconds(0), bool keep_alive = false)
        : keep_alive_(keep_alive),
          ctx_(ssl::context::tls_server),
          acceptor_(ioc_, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)),
          handler_(std::move(handler)),
          delay_(delay) {
        ctx_.use_certificate_chain(asio::buffer(tls.cert_pem));
        const std::string key(tls.key_pem.reveal());
        ctx_.use_private_key(asio::buffer(key), ssl::context::pem);
        accept_ = std::thread([this] {
            for (;;) {
                tcp::socket socket(ioc_);
                boost::system::error_code ec;
                acceptor_.accept(socket, ec);
                if (ec) {
                    return;
                }
                const std::lock_guard lock(mu_);
                workers_.emplace_back([this, s = std::move(socket)]() mutable { serve(std::move(s)); });
            }
        });
    }
    FakeServer(const FakeServer&) = delete;
    FakeServer& operator=(const FakeServer&) = delete;
    ~FakeServer() {
        boost::system::error_code ec;
        acceptor_.close(ec);
        accept_.join();
        const std::lock_guard lock(mu_);
        for (std::thread& t : workers_) {
            t.join();
        }
    }
    [[nodiscard]] std::uint16_t port() const { return acceptor_.local_endpoint().port(); }

    std::atomic<int> requests{0};
    std::atomic<int> connections{0};
    std::atomic<int> peak{0};
    std::mutex seen_mu;
    std::vector<std::pair<std::string, std::string>> seen;  // (Host, Authorization)

private:
    void serve(tcp::socket socket) {
        const int now = ++current_;
        int prev = peak.load();
        while (now > prev && !peak.compare_exchange_weak(prev, now)) {
        }
        ++connections;
        beast::ssl_stream<tcp::socket> stream(std::move(socket), ctx_);
        boost::system::error_code ec;
        stream.handshake(ssl::stream_base::server, ec);
        beast::flat_buffer buf;
        while (!ec) {  // `keep_alive_`: kolejne żądania na tym samym połączeniu
            bhttp::request<bhttp::string_body> req;
            bhttp::read(stream, buf, req, ec);
            if (ec) {
                break;
            }
            ++requests;
            {
                const std::lock_guard lock(seen_mu);
                seen.emplace_back(std::string(req[bhttp::field::host]),
                                  std::string(req[bhttp::field::authorization]));
            }
            std::this_thread::sleep_for(delay_);
            auto res = handler_(req);
            res.keep_alive(keep_alive_);
            res.prepare_payload();
            bhttp::write(stream, res, ec);
            if (!keep_alive_) {
                stream.shutdown(ec);
                break;
            }
        }
        --current_;
    }

    bool keep_alive_;
    asio::io_context ioc_;
    ssl::context ctx_;
    tcp::acceptor acceptor_;
    Handler handler_;
    std::chrono::milliseconds delay_;
    std::atomic<int> current_{0};
    std::mutex mu_;
    std::vector<std::thread> workers_;
    std::thread accept_;
};

bhttp::response<bhttp::string_body> ok(std::string body = "ok") {
    bhttp::response<bhttp::string_body> res{bhttp::status::ok, 11};
    res.body() = std::move(body);
    return res;
}

bhttp::response<bhttp::string_body> redirect(const std::string& location,
                                             bhttp::status status = bhttp::status::found) {
    bhttp::response<bhttp::string_body> res{status, 11};
    res.set(bhttp::field::location, location);
    return res;
}

// Nazwy testowe: `*.test.example` → 127.0.0.1, `lan.test.example` → 192.168.1.10, `meta.test.example` →
// 169.254.169.254, `v6.test.example` → ::1, `mixed.test.example` → 127.0.0.1 i 10.0.0.1.
std::vector<asio::ip::address> fake_dns(const std::string& host) {
    if (host == "lan.test.example") {
        return {asio::ip::make_address("192.168.1.10")};
    }
    if (host == "meta.test.example") {
        return {asio::ip::make_address("169.254.169.254")};
    }
    if (host == "v6.test.example") {
        return {asio::ip::make_address("::1")};
    }
    if (host == "mixed.test.example") {
        return {asio::ip::make_address("127.0.0.1"), asio::ip::make_address("10.0.0.1")};
    }
    return {asio::ip::make_address("127.0.0.1")};
}

// Atrapa na 127.0.0.1: poza loopbackiem IPv4 obowiązuje zwykła polityka adresów publicznych.
bool loopback_v4_or_public(const asio::ip::address& a) {
    return a == asio::ip::make_address("127.0.0.1") || is_public_address(a);
}

PublicHttpsOptions options(const std::string& ca_pem) {
    PublicHttpsOptions o;
    o.allowed_hosts = {"api.test.example",  "*.cdn.test.example", "lan.test.example",
                       "meta.test.example", "v6.test.example",    "mixed.test.example"};
    o.timeout = std::chrono::seconds(5);
    o.extra_ca_pem = ca_pem;
    o.resolve = fake_dns;
    o.address_allowed = loopback_v4_or_public;
    return o;
}

std::string url(const std::string& host, std::uint16_t port, const std::string& path = "/x") {
    return "https://" + host + ":" + std::to_string(port) + path;
}

}  // namespace

TEST_CASE("is_public_address: zakresy prywatne, specjalne i publiczne", "[fast][net]") {
    for (const char* a : {"127.0.0.1",
                          "10.1.2.3",
                          "172.16.0.1",
                          "172.31.255.255",
                          "192.168.0.1",
                          "169.254.169.254",
                          "100.64.0.1",
                          "0.0.0.0",
                          "224.0.0.1",
                          "255.255.255.255",
                          "192.0.2.1",
                          "::1",
                          "::",
                          "fe80::1",
                          "fc00::1",
                          "fd12::1",
                          "::ffff:10.0.0.1",
                          "::ffff:127.0.0.1",
                          "2001:db8::1",
                          "ff02::1",
                          "64:ff9b::a00:1",
                          "2002:a00:1::1",
                          "::a00:1"}) {
        INFO(a);
        CHECK_FALSE(is_public_address(asio::ip::make_address(a)));
    }
    for (const char* a :
         {"8.8.8.8", "1.1.1.1", "172.32.0.1", "100.128.0.1", "2a00:1450:4001::1", "::ffff:8.8.8.8"}) {
        INFO(a);
        CHECK(is_public_address(asio::ip::make_address(a)));
    }
}

TEST_CASE("PublicHttps: zaufany certyfikat i nazwa - odpowiedz, Host z portem", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok("dane"); });
    PublicHttpsClient client(options(tls.cert_pem));
    const auto res = client.send({.url = url("api.test.example", server.port())});
    REQUIRE(res.has_value());
    CHECK(res->body() == "dane");
    CHECK(server.seen.front().first == "api.test.example:" + std::to_string(server.port()));
}

TEST_CASE("PublicHttps R5-02: host spoza allowlisty, http, IP, dane logowania - bez polaczenia",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(); });
    PublicHttpsClient client(options(tls.cert_pem));
    const std::string p = std::to_string(server.port());
    for (const std::string& u :
         {"https://inny.test.example:" + p + "/", "http://api.test.example:" + p + "/",
          "https://127.0.0.1:" + p + "/", "https://[::1]:" + p + "/",
          "https://user:pass@api.test.example:" + p + "/", "https://cdn.test.example:" + p + "/",
          "https://api.test.example:" + p + "/a b", std::string("ftp://api.test.example/")}) {
        INFO(u);
        const auto res = client.send({.url = u});
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == NetErrc::blocked);
    }
    CHECK(server.requests.load() == 0);
}

TEST_CASE("PublicHttps R5-02: nazwa z allowlisty rozwiazana na adres prywatny - odrzucona", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(); });
    // Domyślna polityka (bez wyjątku dla atrapy): 127.0.0.1 też odrzucone.
    PublicHttpsOptions strict = options(tls.cert_pem);
    strict.address_allowed = nullptr;
    PublicHttpsClient plain(strict);
    CHECK(plain.send({.url = url("api.test.example", server.port())}).error().code == NetErrc::blocked);
    PublicHttpsClient client(options(tls.cert_pem));
    for (const char* host :
         {"lan.test.example", "meta.test.example", "v6.test.example", "mixed.test.example"}) {
        INFO(host);
        CHECK(client.send({.url = url(host, server.port())}).error().code == NetErrc::blocked);
    }
    CHECK(server.requests.load() == 0);
}

TEST_CASE("PublicHttps R5-02: przekierowania - allowlista, adres, http, limit, Authorization",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example", "a.cdn.test.example"});
    std::uint16_t port = 0;
    FakeServer server(tls, [&port](const bhttp::request<bhttp::string_body>& req) {
        const std::string t(req.target());
        const std::string p = std::to_string(port);
        if (t == "/do-cdn") {
            return redirect("https://a.cdn.test.example:" + p + "/plik");
        }
        if (t == "/wzgledne") {
            return redirect("/plik", bhttp::status::moved_permanently);
        }
        if (t == "/do-lan") {
            return redirect("https://lan.test.example:" + p + "/plik");
        }
        if (t == "/do-meta") {
            return redirect("https://169.254.169.254/latest/meta-data/");
        }
        if (t == "/do-http") {
            return redirect("http://api.test.example:" + p + "/plik");
        }
        if (t == "/do-obcego") {
            return redirect("https://zly.example.com/plik");
        }
        if (t.starts_with("/petla")) {
            return redirect("/petla" + std::to_string(t.size()));
        }
        return ok("plik");
    });
    port = server.port();
    PublicHttpsClient client(options(tls.cert_pem));
    const auto with_auth = [&](const std::string& path) {
        return PublicRequest{.url = url("api.test.example", port, path),
                             .headers = {{"Authorization", "Bearer tajne"}}};
    };

    // Inny host z allowlisty: idzie, ale bez Authorization.
    const auto cdn = client.send(with_auth("/do-cdn"));
    REQUIRE(cdn.has_value());
    CHECK(cdn->body() == "plik");
    // Ten sam host: Authorization zostaje.
    REQUIRE(client.send(with_auth("/wzgledne")).has_value());
    {
        const std::lock_guard lock(server.seen_mu);
        REQUIRE(server.seen.size() == 4);
        CHECK(server.seen[0].second == "Bearer tajne");
        CHECK(server.seen[1].first.starts_with("a.cdn.test.example:"));
        CHECK(server.seen[1].second.empty());
        CHECK(server.seen[3].second == "Bearer tajne");
    }
    const int before = server.requests.load();
    for (const char* path : {"/do-lan", "/do-meta", "/do-http", "/do-obcego", "/petla"}) {
        INFO(path);
        const auto res = client.send(with_auth(path));
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == NetErrc::blocked);
    }
    // Cele przekierowań nie dostały żadnego żądania: 4 pierwsze skoki + 4 skoki pętli (1 + 3 przekierowania).
    CHECK(server.requests.load() == before + 4 + 4);
}

TEST_CASE("PublicHttps: certyfikat spoza zaufanych i inna nazwa w certyfikacie - blad TLS", "[fast][net]") {
    const Dir dir;
    const auto good = material(dir, "a", {"api.test.example"});
    const auto other_name = material(dir, "b", {"inny.test.example"});
    {
        FakeServer server(good, [](const auto&) { return ok(); });
        PublicHttpsClient untrusted(options(""));  // tylko magazyn Windows: certyfikat testowy nieznany
        CHECK(untrusted.send({.url = url("api.test.example", server.port())}).error().code == NetErrc::tls);
        CHECK(server.requests.load() == 0);
    }
    {
        FakeServer server(other_name, [](const auto&) { return ok(); });
        PublicHttpsClient client(options(other_name.cert_pem));  // zaufany, ale wystawiony na inną nazwę
        CHECK(client.send({.url = url("api.test.example", server.port())}).error().code == NetErrc::tls);
        CHECK(server.requests.load() == 0);
    }
}

TEST_CASE("PublicHttps: limit tresci, plik docelowy i usuniecie przy bledzie", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(std::string(5000, 'x')); });
    PublicHttpsOptions o = options(tls.cert_pem);
    o.max_response_bytes = 4000;
    PublicHttpsClient client(o);
    CHECK(client.send({.url = url("api.test.example", server.port())}).error().code == NetErrc::too_large);
    // HEAD: rozmiar pliku ponad limitem to nie treść (RetroArch, 244 MB).
    const auto head =
        client.send({.method = bhttp::verb::head, .url = url("api.test.example", server.port())});
    REQUIRE(head.has_value());
    CHECK((*head)[bhttp::field::content_length] == "5000");
    CHECK(head->body().empty());

    const auto file = dir.path / u8"pobrane ż.bin";
    std::uint64_t got = 0;
    std::uint64_t all = 0;
    PublicRequest watched{.url = url("api.test.example", server.port())};
    watched.progress = [&](std::uint64_t done, std::uint64_t total) {
        got = done;
        all = total;
    };
    const auto saved = client.send_to_file(watched, file, 5000);
    CHECK(got == 5000);  // 8-83: postęp kończy się na całości
    CHECK(all == 5000);
    REQUIRE(saved.has_value());
    CHECK(saved->result() == bhttp::status::ok);
    CHECK(std::filesystem::file_size(file) == 5000);
    CHECK(client.send_to_file({.url = url("api.test.example", server.port())}, file, 4999).error().code ==
          NetErrc::too_large);
    CHECK_FALSE(std::filesystem::exists(file));
}

TEST_CASE("PublicHttps 8-96: duzy plik zapisywany duzymi porcjami", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    constexpr std::size_t kSize = std::size_t{1} << 20U;
    FakeServer server(tls, [](const auto&) { return ok(std::string(kSize, 'x')); });
    PublicHttpsClient client(options(tls.cert_pem));
    int parts = 0;
    PublicRequest r{.url = url("api.test.example", server.port())};
    r.progress = [&](std::uint64_t, std::uint64_t) { ++parts; };
    const auto file = dir.path / "duzy.bin";
    REQUIRE(client.send_to_file(r, file, kSize).has_value());
    CHECK(std::filesystem::file_size(file) == kSize);
    CHECK(parts < 512);  // po 512 bajtów było ich 2048
}

TEST_CASE("PublicHttps 8-5b: cancel przerywa pobieranie i nie wpuszcza nastepnych", "[fast][net]") {
    using namespace std::chrono_literals;
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    std::atomic<bool> asked{false};
    FakeServer server(tls, [&](const auto&) {
        asked = true;
        std::this_thread::sleep_for(2s);
        return ok("x");
    });
    PublicHttpsClient client(options(tls.cert_pem));
    const auto file = dir.path / "plik.bin";
    std::thread stop([&] {
        while (!asked) {
            std::this_thread::sleep_for(5ms);
        }
        client.cancel();
    });
    const auto from = std::chrono::steady_clock::now();
    const auto saved = client.send_to_file({.url = url("api.test.example", server.port())}, file, 5000);
    const auto took = std::chrono::steady_clock::now() - from;
    stop.join();
    REQUIRE_FALSE(saved.has_value());
    CHECK(took < 1900ms);
    CHECK_FALSE(std::filesystem::exists(file));
    CHECK_FALSE(client.send({.url = url("api.test.example", server.port())}).has_value());
    CHECK(server.connections == 1);
}

TEST_CASE("PublicHttps 8-23: cancel budzi zadania czekajace na miejsce i na odstep", "[fast][net]") {
    using namespace std::chrono_literals;
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(); });
    PublicHttpsOptions o = options(tls.cert_pem);
    o.max_connections = 1;
    o.min_interval = 20s;
    PublicHttpsClient client(o);
    const auto send = [&] {
        return client.send({.url = url("api.test.example", server.port())}).has_value();
    };
    REQUIRE(send());
    const auto from = std::chrono::steady_clock::now();
    auto spaced = std::async(std::launch::async, send);  // jedno czeka na odstęp, drugie na miejsce
    auto queued = std::async(std::launch::async, send);
    CHECK(spaced.wait_for(100ms) == std::future_status::timeout);
    client.cancel();
    CHECK_FALSE(spaced.get());
    CHECK_FALSE(queued.get());
    CHECK(std::chrono::steady_clock::now() - from < 10s);
}

TEST_CASE("PublicHttps: odstep miedzy zadaniami do hosta i limit rownoczesnych polaczen", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(); }, std::chrono::milliseconds(150));
    PublicHttpsOptions o = options(tls.cert_pem);
    o.max_connections = 2;
    PublicHttpsClient parallel(o);
    std::vector<std::thread> threads;
    std::atomic<int> done{0};
    for (int i = 0; i < 6; ++i) {
        threads.emplace_back([&] {
            if (parallel.send({.url = url("api.test.example", server.port())})) {
                ++done;
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    CHECK(done.load() == 6);
    CHECK(server.peak.load() <= 2);

    o.max_connections = 4;
    o.min_interval = std::chrono::milliseconds(200);
    PublicHttpsClient paced(o);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 3; ++i) {
        REQUIRE(paced.send({.url = url("api.test.example", server.port())}).has_value());
    }
    CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(400));
}

TEST_CASE("PublicHttps: keep-alive - jedno polaczenie na grupe, nowe dla innej grupy, zamkniete ponowione",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    const auto get = [&](PublicHttpsClient& c, std::uint16_t port, const std::string& group) {
        return c.send({.url = url("api.test.example", port), .connection_group = group});
    };
    {
        FakeServer server(tls, [](const auto&) { return ok(); }, std::chrono::milliseconds(0), true);
        PublicHttpsOptions o = options(tls.cert_pem);
        o.keep_alive = true;
        PublicHttpsClient client(o);
        for (int i = 0; i < 3; ++i) {
            auto r = get(client, server.port(), "gra1");
            REQUIRE(r.has_value());
            CHECK(r->body() == "ok");
        }
        CHECK(server.requests.load() == 3);
        CHECK(server.connections.load() == 1);  // ta sama gra: jedno połączenie
        REQUIRE(get(client, server.port(), "gra2").has_value());
        REQUIRE(get(client, server.port(), "gra2").has_value());
        CHECK(server.connections.load() == 2);  // inna gra: nowe połączenie
    }
    {
        // Serwer zamyka połączenie po odpowiedzi: połączenie z puli nie działa, żądanie idzie nowym.
        FakeServer server(tls, [](const auto&) { return ok(); });
        PublicHttpsOptions o = options(tls.cert_pem);
        o.keep_alive = true;
        PublicHttpsClient client(o);
        for (int i = 0; i < 3; ++i) {
            REQUIRE(get(client, server.port(), "gra1").has_value());
        }
        CHECK(server.requests.load() == 3);
    }
    {
        FakeServer server(tls, [](const auto&) { return ok(); }, std::chrono::milliseconds(0), true);
        PublicHttpsClient client(options(tls.cert_pem));  // bez keep_alive: zawsze nowe
        for (int i = 0; i < 2; ++i) {
            REQUIRE(get(client, server.port(), "gra1").has_value());
        }
        CHECK(server.connections.load() == 2);
    }
}

TEST_CASE("PublicHttps 8-112: za duza odpowiedz na polaczeniu z puli nie jest pobierana drugi raz",
          "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    std::atomic<bool> large{false};
    FakeServer server(
        tls, [&large](const auto&) { return large ? ok(std::string(5000, 'x')) : ok(); },
        std::chrono::milliseconds(0), true);
    PublicHttpsOptions o = options(tls.cert_pem);
    o.keep_alive = true;
    o.max_response_bytes = 4000;
    PublicHttpsClient client(o);
    const auto get = [&] {
        return client.send({.url = url("api.test.example", server.port()), .connection_group = "gra"});
    };
    REQUIRE(get().has_value());
    large = true;
    CHECK(get().error().code == NetErrc::too_large);
    CHECK(server.requests.load() == 2);
}

TEST_CASE("PublicHttps: naglowek ze znakiem nowej linii odrzucony", "[fast][net]") {
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    FakeServer server(tls, [](const auto&) { return ok(); });
    PublicHttpsClient client(options(tls.cert_pem));
    const PublicRequest req{.url = url("api.test.example", server.port()),
                            .headers = {{"Range", "bytes=0-1\r\nX-Wstrzykniety: 1"}}};
    CHECK(client.send(req).error().code == NetErrc::blocked);
    CHECK(server.requests.load() == 0);
}

// Ręcznie (CI nie uruchamia, wymaga internetu): prawdziwy host z CA z magazynu Windows, domyślny DNS i
// polityka. Uruchomienie: es_net_tests.exe "[.live]"
TEST_CASE("PublicHttps: prawdziwy host GOG przez magazyn CA Windows", "[.live]") {
    PublicHttpsOptions o;
    o.allowed_hosts = {"api.gog.com"};
    PublicHttpsClient client(o);
    const auto res = client.send({.url = "https://api.gog.com/products/1207658924"});
    REQUIRE(res.has_value());
    CHECK(res->result_int() < 500);
}

TEST_CASE("Events 8-24: wysylka po limicie czasu konczy zapis i zamyka polaczenie", "[fast][net]") {
    using namespace std::chrono_literals;
    const Dir dir;
    const auto tls = material(dir, "a", {"api.test.example"});
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_server);
    ctx.use_certificate_chain(asio::buffer(tls.cert_pem));
    const std::string key(tls.key_pem.reveal());
    ctx.use_private_key(asio::buffer(key), ssl::context::pem);
    tcp::acceptor acceptor(ioc, tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
    std::promise<void> done;
    std::thread server([&, finished = done.get_future()] {
        tcp::socket socket(ioc);
        boost::system::error_code ec;
        std::ignore = acceptor.accept(socket, ec);
        beast::websocket::stream<beast::ssl_stream<tcp::socket>> ws(std::move(socket), ctx);
        ws.next_layer().handshake(ssl::stream_base::server, ec);
        ws.accept(ec);
        finished.wait();  // serwer przestaje czytać: bufory gniazda się zapełniają
    });
    es::net::EventsOptions o;
    o.connect_timeout = 1s;
    es::net::EventsClient client({{"127.0.0.1", acceptor.local_endpoint().port()}}, tls.spki_sha256,
                                 "api.test.example", o);
    const auto connected = client.connect("token");
    if (connected) {
        const auto sent = client.send(std::string(std::size_t{64} << 20U, 'x'));
        CHECK((!sent && sent.error().code == NetErrc::timeout));
        CHECK_FALSE(client.read(10ms).has_value());
        CHECK_FALSE(client.send("x").has_value());
    }
    done.set_value();
    server.join();
    REQUIRE(connected.has_value());
}

TEST_CASE("A2-2: martwy pierwszy adres nie wstrzymuje kanalu zdarzen na caly limit", "[net]") {
    // 192.0.2.1 (RFC 5737) nie istnieje; drugi adres odmawia od razu.
    es::net::EventsClient client({{"192.0.2.1", 8443}, {"127.0.0.1", 1}}, std::string(64, 'a'),
                                 "api.test.example");
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(client.connect("token").has_value());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(8));
}
