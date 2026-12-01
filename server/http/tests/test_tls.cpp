// Transport TLS (ADR 0006, 0007; R3-15): pin SPKI, tylko TLS 1.3, 431, 413, limity strefy publicznej.
#include "es/srv/http/tls_server.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <catch2/catch_test_macros.hpp>
#include <openssl/pem.h>
#include <openssl/ssl.h>

#include <filesystem>
#include <random>

using namespace es::srv;
using namespace es::srv::http;
namespace asio = boost::asio;
namespace beast = boost::beast;
namespace ssl = asio::ssl;
using asio::ip::tcp;

namespace {

class FakeHasher final : public app::PasswordHasher {
public:
    std::string hash(std::string_view p) override { return "h:" + std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        return stored == "h:" + std::string(p);
    }
};

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        std::random_device rd;
        path = std::filesystem::temp_directory_path() /
               ("es_tls_test_" + std::to_string(rd()) + std::to_string(rd()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct Fixture {
    TempDir dir;
    infra::Database db;
    infra::AccountStore store;
    FakeHasher hasher;
    app::AuthService auth;
    infra::TlsMaterial tls;
    infra::LibraryStore library_store;
    app::LibraryService library;
    Dispatcher dispatcher;
    std::unique_ptr<TlsServer> server;

    static infra::Database migrated() {
        auto db = infra::Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(infra::migrate(*db, infra::server_migrations()).has_value());
        return std::move(*db);
    }
    static infra::TlsMaterial material(const std::filesystem::path& dir) {
        auto secrets = infra::SecretStore::open(dir / "secrets.bin").value();
        infra::CertStore certs(dir / "tls", secrets);
        return certs.load_or_create(infra::CertSubject{{"localhost"}, {"127.0.0.1"}}).value();
    }

    explicit Fixture(PublicLimits limits = {})
        : db(migrated()),
          store(db),
          auth(store, hasher, app::AuthConfig{std::string(32, 'a')}, [] { return app::UnixMs{1'000}; }),
          tls(material(dir.path)),
          library_store(db),
          library(library_store),
          dispatcher(auth, library,
                     ServerIdentity{std::string(32, 'a'), "Dom", "0.1.0", tls.spki_sha256, {"127.0.0.1"}},
                     [] { return app::UnixMs{1'000}; }) {
        TlsServerOptions o;
        o.listeners = {
            Listener{tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), es::api::NetworkZone::private_},
            Listener{tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), es::api::NetworkZone::public_}};
        o.cert_pem = tls.cert_pem;
        o.key_pem = std::string(tls.key_pem.reveal());
        o.public_limits = limits;
        auto s = TlsServer::start(std::move(o), dispatcher);
        REQUIRE(s.has_value());
        server = std::move(*s);
    }
};

// Klient z przypięciem SPKI: certyfikat nie jest weryfikowany przez CA, tylko odcisk klucza po uzgodnieniu.
struct Client {
    asio::io_context ioc;
    ssl::context ctx{ssl::context::tls_client};
    std::unique_ptr<beast::ssl_stream<beast::tcp_stream>> stream;

    explicit Client(bool tls12_only = false) {
        ctx.set_verify_mode(ssl::verify_none);
        if (tls12_only) {
            SSL_CTX_set_max_proto_version(ctx.native_handle(), TLS1_2_VERSION);
        }
    }

    bool connect(const tcp::endpoint& ep) {
        stream = std::make_unique<beast::ssl_stream<beast::tcp_stream>>(ioc, ctx);
        boost::system::error_code ec;
        beast::get_lowest_layer(*stream).expires_after(std::chrono::seconds(5));
        beast::get_lowest_layer(*stream).connect(ep, ec);
        if (ec) {
            return false;
        }
        stream->handshake(ssl::stream_base::client, ec);
        return !ec;
    }

    std::string peer_spki() {
        X509* cert = SSL_get1_peer_certificate(stream->native_handle());
        REQUIRE(cert != nullptr);
        BIO* bio = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(bio, cert);
        char* data = nullptr;
        const long n = BIO_get_mem_data(bio, &data);
        const std::string pem(data, static_cast<std::size_t>(n));
        BIO_free(bio);
        X509_free(cert);
        return infra::spki_sha256_of_cert(pem).value();
    }

    std::optional<Response> send(Request req) {
        boost::system::error_code ec;
        beast::get_lowest_layer(*stream).expires_after(std::chrono::seconds(5));
        bhttp::write(*stream, req, ec);
        if (ec) {
            return std::nullopt;
        }
        beast::flat_buffer buffer;
        Response res;
        bhttp::read(*stream, buffer, res, ec);
        if (ec) {
            return std::nullopt;
        }
        return res;
    }
};

Request info_request() {
    Request req{bhttp::verb::get, "/api/v1/info", 11};
    req.set(bhttp::field::host, "127.0.0.1");
    return req;
}

}  // namespace

TEST_CASE("TLS: klient z pinem SPKI dostaje /info przez TLS 1.3", "[fast][tls]") {
    Fixture f;
    Client c;
    REQUIRE(c.connect(f.server->bound()[0]));
    CHECK(c.peer_spki() == f.tls.spki_sha256);
    CHECK(std::string(SSL_get_version(c.stream->native_handle())) == "TLSv1.3");
    const auto res = c.send(info_request());
    REQUIRE(res.has_value());
    CHECK(res->result() == bhttp::status::ok);
    const auto info = es::api::parse_server_info(res->body()).value();
    CHECK(info.zone == es::api::NetworkZone::private_);
    CHECK(info.spki_sha256 == f.tls.spki_sha256);
    // Ta sama sesja dalej działa (keep-alive), strefa publiczna z drugiego nasłuchu.
    Client pub;
    REQUIRE(pub.connect(f.server->bound()[1]));
    CHECK(es::api::parse_server_info(pub.send(info_request())->body()).value().zone ==
          es::api::NetworkZone::public_);
}

TEST_CASE("TLS: klient tylko z TLS 1.2 nie nawiazuje polaczenia", "[fast][tls]") {
    Fixture f;
    Client old(true);
    CHECK_FALSE(old.connect(f.server->bound()[0]));
}

TEST_CASE("TLS R3-15: naglowek ponad 16 KiB to 431, Content-Length ponad limit trasy to 413", "[fast][tls]") {
    Fixture f;
    Client c;
    REQUIRE(c.connect(f.server->bound()[0]));
    Request big = info_request();
    big.set("X-Wypelnienie", std::string(20'000, 'a'));
    const auto too_big = c.send(big);
    REQUIRE(too_big.has_value());
    CHECK(too_big->result_int() == 431);
    CHECK(es::api::parse_problem(too_big->body()).has_value());

    Client c2;
    REQUIRE(c2.connect(f.server->bound()[0]));
    Request post{bhttp::verb::post, "/api/v1/auth/token", 11};
    post.set(bhttp::field::host, "127.0.0.1");
    post.set(bhttp::field::content_type, "application/json");
    post.body() = std::string(5000, 'x');
    post.prepare_payload();
    const auto res = c2.send(post);
    REQUIRE(res.has_value());
    CHECK(res->result() == bhttp::status::payload_too_large);
}

TEST_CASE("TLS: strefa publiczna - limit polaczen na adres i zadan na sekunde (ADR 0007)", "[fast][tls]") {
    Fixture f(PublicLimits{32, 2, 3});
    const tcp::endpoint pub = f.server->bound()[1];
    Client a;
    Client b;
    Client c;
    REQUIRE(a.connect(pub));
    REQUIRE(b.connect(pub));
    CHECK_FALSE(c.connect(pub));  // trzecie połączenie z tego samego adresu odrzucone

    int ok = 0;
    int limited = 0;
    // Do 20 szybkich żądań: nawet przez granicę sekundy limit 3/s musi dać 429.
    for (int i = 0; i < 20; ++i) {
        const auto res = a.send(info_request());
        if (!res) {
            break;
        }
        (res->result() == bhttp::status::ok ? ok : limited) += 1;
        if (res->result() == bhttp::status::too_many_requests) {
            break;
        }
    }
    CHECK(ok >= 3);
    CHECK(limited == 1);
}
