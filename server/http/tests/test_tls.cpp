// Transport TLS (ADR 0006, 0007; R3-15): pin SPKI, tylko TLS 1.3, 431, 413, limity strefy publicznej; kanał
// zdarzeń WebSocket (docs/api/events.md §2–6) przez prawdziwe gniazdo z krótkimi czasami.
#include "es/common/diag.hpp"
#include "es/srv/http/tls_server.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <catch2/catch_test_macros.hpp>
#include <openssl/pem.h>
#include <openssl/ssl.h>

#include <atomic>
#include <filesystem>
#include <map>
#include <random>
#include <thread>

using namespace es::srv;
using namespace es::srv::http;
namespace asio = boost::asio;
namespace beast = boost::beast;
namespace ssl = asio::ssl;
namespace websocket = beast::websocket;
namespace api = es::api;
using asio::ip::tcp;
using namespace std::chrono_literals;

namespace {

const std::string kHasloTestowe = "bardzo-dlugie-haslo";  // skipcq: SCT-A000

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
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

EventsOptions fast_events() {
    EventsOptions e;
    e.auth_timeout = 300ms;
    e.watchdog = 50ms;
    e.tick = 50ms;
    e.revalidate = 100ms;
    return e;
}

const app::Peer kPeer{api::NetworkZone::private_, "127.0.0.1"};

struct Fixture {
    TempDir dir;
    infra::Database db;
    infra::AccountStore store;
    FakeHasher hasher;
    std::atomic<app::UnixMs> clock{1'000'000};
    app::AuthService auth;
    infra::TlsMaterial tls;
    infra::LibraryStore library_store;
    app::LibraryService library;
    infra::GameStore game_store;
    infra::MediaStore media_store;
    app::GameService games;
    app::MediaService media;
    infra::ContentStore content_store;
    app::PackageService packages;
    Dispatcher dispatcher;
    EventHub hub;
    std::map<std::string, std::string> device_tokens;  // login → token ostatniego urządzenia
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

    explicit Fixture(PublicLimits limits = {}, EventsOptions events = fast_events(),
                     EventHubOptions hub_options = {}, const std::string& tunnel_host = {})
        : db(migrated()),
          store(db),
          auth(store, hasher, app::AuthConfig{std::string(32, 'a')}, [this] { return clock.load(); }),
          tls(material(dir.path)),
          library_store(db),
          library(library_store),
          game_store(db),
          media_store(dir.path / "media", db),
          games(library_store, game_store, media_store, app::GameConfig{}, [this] { return clock.load(); }),
          media(media_store),
          content_store(dir.path / "store", db),
          packages(content_store),
          dispatcher(auth, library, games, media, packages,
                     ServerIdentity{std::string(32, 'a'), "Dom", "0.1.0", tls.spki_sha256, {"127.0.0.1"}},
                     [this] { return clock.load(); }),
          hub(auth, library_store, hub_options, [this] { return clock.load(); }) {
        TlsServerOptions o;
        o.listeners = {
            Listener{tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), api::NetworkZone::private_},
            Listener{tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), api::NetworkZone::public_}};
        o.cert_pem = tls.cert_pem;
        o.key_pem = std::string(tls.key_pem.reveal());
        o.public_limits = limits;
        if (!tunnel_host.empty()) {
            o.tunnel_host = tunnel_host;
            dispatcher.set_hosts({"127.0.0.1", tunnel_host});
        }
        o.events = events;
        auto s = TlsServer::start(std::move(o), dispatcher, hub);
        REQUIRE(s.has_value());
        server = std::move(*s);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;
    ~Fixture() { server->stop(); }

    // (principal, access_token) nowego urządzenia konta `login`; baza pod muteksem hubu.
    std::pair<app::Principal, std::string> device(const std::string& login) {
        const std::lock_guard lock(hub.db_mutex());
        const auto user = store.find_user_by_login(login).value();
        const app::Id user_id =
            user ? user->first.id : auth.create_user(login, kHasloTestowe, api::UserRole::user).value();
        const auto code = auth.create_enroll_code(user_id, "local:x").value();
        const auto enrolled =
            auth.enroll(api::EnrollRequest{login, kHasloTestowe, "PC", code.code}, kPeer).value();
        device_tokens[login] = *enrolled.device_token;
        const auto token = auth.issue_access_token(*enrolled.device_token, kPeer).value();
        return {auth.authenticate(token.access_token).value(), token.access_token};
    }

    // Nowy token dostępu ostatniego urządzenia konta `login` (odnowienie).
    std::string renew(const std::string& login) {
        const std::lock_guard lock(hub.db_mutex());
        return auth.issue_access_token(device_tokens.at(login), kPeer).value().access_token;
    }

    domain::Game add_game(const std::string& title) {
        const std::lock_guard lock(hub.db_mutex());
        domain::Game g;
        g.title = title;
        g.sort_title = title;
        return library_store.save_game(g, std::to_string(next_pid++)).value();
    }
    int next_pid = 100;

    std::int64_t server_rev() {
        const std::lock_guard lock(hub.db_mutex());
        return library_store.server_rev().value();
    }

    [[nodiscard]] tcp::endpoint private_ep() const { return server->bound()[0]; }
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

// Klient kanału zdarzeń. Odczyty są asynchroniczne z limitem czasu na gnieździe, żeby test nigdy nie wisiał.
struct WsClient {
    asio::io_context ioc;
    ssl::context ctx{ssl::context::tls_client};
    std::unique_ptr<websocket::stream<beast::ssl_stream<beast::tcp_stream>>> ws;
    int http_status = 0;
    std::optional<std::uint16_t> close_code;
    std::int64_t seq = 0;

    WsClient() { ctx.set_verify_mode(ssl::verify_none); }

    bool connect(const tcp::endpoint& ep, const std::string& token = {}, bool origin = false,
                 const std::string& target = "/api/v1/events") {
        ws = std::make_unique<websocket::stream<beast::ssl_stream<beast::tcp_stream>>>(ioc, ctx);
        boost::system::error_code ec;
        beast::get_lowest_layer(*ws).connect(ep, ec);
        REQUIRE_FALSE(ec);
        ws->next_layer().handshake(ssl::stream_base::client, ec);
        REQUIRE_FALSE(ec);
        ws->set_option(websocket::stream_base::decorator([token, origin](websocket::request_type& r) {
            if (!token.empty()) {
                r.set(bhttp::field::authorization, "Bearer " + token);
            }
            if (origin) {
                r.set(bhttp::field::origin, "https://evil.example");
            }
        }));
        websocket::response_type res;
        ws->handshake(res, "127.0.0.1", target, ec);
        http_status = res.result_int();
        return !ec;
    }

    // Następna ramka; nullopt = zamknięcie (kod w `close_code`) albo brak ramki w `timeout`.
    std::optional<api::EventFrame> read(std::chrono::milliseconds timeout = 3s) {
        beast::flat_buffer b;
        boost::system::error_code ec;
        beast::get_lowest_layer(*ws).expires_after(timeout);
        ws->async_read(b, [&](boost::system::error_code e, std::size_t) { ec = e; });
        ioc.restart();
        ioc.run();
        if (ec) {
            if (ec == websocket::error::closed) {
                close_code = ws->reason().code;
            }
            return std::nullopt;
        }
        return api::parse_event_frame(beast::buffers_to_string(b.data()), api::kMaxServerFrame).value();
    }

    // Czyta do pierwszej ramki typu `T` (pomija inne), nullopt przy zamknięciu.
    template <class T>
    std::optional<T> next(std::chrono::milliseconds timeout = 3s) {
        while (auto f = read(timeout)) {
            if (const T* e = std::get_if<T>(&f->data)) {
                return *e;
            }
        }
        return std::nullopt;
    }

    // Czeka na zamknięcie, pomijając ramki; zwraca kod.
    std::optional<std::uint16_t> wait_close(std::chrono::milliseconds timeout = 3s) {
        while (read(timeout)) {
        }
        return close_code;
    }

    void send(const api::EventData& data) { send_text(api::to_json(api::EventFrame{++seq, data})); }
    void send_text(const std::string& text) {
        ws->text(true);
        ws->write(asio::buffer(text));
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
    const auto info = api::parse_server_info(res->body()).value();
    CHECK(info.zone == api::NetworkZone::private_);
    CHECK(info.spki_sha256 == f.tls.spki_sha256);
    // Strefa publiczna z drugiego nasłuchu.
    Client pub;
    REQUIRE(pub.connect(f.server->bound()[1]));
    CHECK(api::parse_server_info(pub.send(info_request())->body()).value().zone == api::NetworkZone::public_);
}

TEST_CASE("TLS 7-18: diagnostyka zapisuje zapytanie z kodem i czasami", "[fast][tls]") {
    std::vector<std::string> got;
    {
        const es::common::diag::Session session([&](std::string_view s) { got.emplace_back(s); });
        Fixture f;
        Client c;
        REQUIRE(c.connect(f.server->bound()[0]));
        REQUIRE(c.send(info_request()).has_value());
        REQUIRE(c.send(info_request()).has_value());  // druga odpowiedź: wpis pierwszej już jest
    }
    REQUIRE_FALSE(got.empty());
    CHECK(got[0].starts_with("http GET /api/v1/info: 200, obsługa "));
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
    CHECK(api::parse_problem(too_big->body()).has_value());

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

TEST_CASE("TLS: goscie tunelu maja osobne limity, naglowek dziala tylko pod nazwa tunelu", "[fast][tls]") {
    Fixture f(PublicLimits{32, 1, 3}, fast_events(), {}, "gry.example.org");
    // Czy 20 szybkich żądań jednym połączeniem trafia na limit 3/s; `guest(i)` = adres z nagłówka.
    const auto limited = [&](const tcp::endpoint& to, const std::string& host, auto guest) {
        Client c;
        REQUIRE(c.connect(to));
        for (int i = 0; i < 20; ++i) {
            Request r = info_request();
            r.set(bhttp::field::host, host);
            r.set("CF-Connecting-IP", guest(i));
            const auto res = c.send(r);
            REQUIRE(res.has_value());
            if (res->result() == bhttp::status::too_many_requests) {
                return true;
            }
            REQUIRE(res->result() == bhttp::status::ok);
            CHECK(api::parse_server_info(res->body()).value().zone ==
                  (to == f.server->bound()[1] ? api::NetworkZone::public_ : api::NetworkZone::private_));
        }
        return false;
    };
    const tcp::endpoint pub = f.server->bound()[1];
    const auto many = [](int i) { return "203.0.113." + std::to_string(i + 1); };
    const auto one = [](int) { return std::string("203.0.113.1"); };
    const auto v6 = [](int i) { return "2001:db8:1:2::" + std::to_string(i + 1); };  // jedna sieć /64
    const auto junk = [](int i) { return "zly" + std::to_string(i); };
    CHECK_FALSE(limited(pub, "gry.example.org", many));
    CHECK(limited(pub, "gry.example.org", one));
    CHECK(limited(pub, "gry.example.org", v6));
    CHECK(limited(pub, "gry.example.org", junk));
    CHECK(limited(pub, "127.0.0.1", many));  // inny Host: nagłówek pominięty

    Client a;
    Client b;
    REQUIRE(a.connect(pub));
    REQUIRE(b.connect(pub));  // limit połączeń na adres nie dotyczy samego tunelu
}

TEST_CASE("TLS: zamkniecie serwera przy otwartych polaczeniach publicznych nie zawisa", "[fast][tls]") {
    // Klienci żyją dłużej niż serwer: ramki ich połączeń niszczy dopiero koniec serwera.
    for (int i = 0; i < 5; ++i) {
        Client a;
        Client b;
        const Fixture f;
        REQUIRE(a.connect(f.server->bound()[1]));
        REQUIRE(b.connect(f.server->bound()[1]));
    }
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

TEST_CASE("Zdarzenia: przed upgrade query 400, Origin 403, zly token 401, bez upgrade 400",
          "[fast][tls][events]") {
    Fixture f;
    const auto [who, token] = f.device("alice");
    WsClient query;
    CHECK_FALSE(query.connect(f.private_ep(), token, false, "/api/v1/events?access_token=x"));
    CHECK(query.http_status == 400);
    WsClient origin;
    CHECK_FALSE(origin.connect(f.private_ep(), token, true));
    CHECK(origin.http_status == 403);
    WsClient bad;
    CHECK_FALSE(bad.connect(f.private_ep(), "esa_" + std::string(43, 'Z')));
    CHECK(bad.http_status == 401);

    Client plain;
    REQUIRE(plain.connect(f.private_ep()));
    Request req{bhttp::verb::get, "/api/v1/events", 11};
    req.set(bhttp::field::host, "127.0.0.1");
    CHECK(plain.send(req)->result() == bhttp::status::bad_request);
}

TEST_CASE("Zdarzenia: hello po naglowku, delta po zapisie gry, ping klienta dostaje pong",
          "[fast][tls][events]") {
    Fixture f;
    f.add_game("Start");
    std::this_thread::sleep_for(150ms);  // pierwszy takt hubu zapamiętuje `rev`
    const auto [who, token] = f.device("alice");
    WsClient c;
    REQUIRE(c.connect(f.private_ep(), token));
    const auto hello = c.next<api::HelloEvent>();
    REQUIRE(hello.has_value());
    CHECK(hello->server_id == std::string(32, 'a'));
    CHECK(hello->device_id == who.device.id);
    CHECK(hello->zone == api::NetworkZone::private_);
    CHECK(hello->token_expires_at == who.token_expires_at);
    CHECK(hello->server_rev == f.server_rev());

    const auto game = f.add_game("Nowa");
    const auto delta = c.next<api::LibraryDeltaEvent>();
    REQUIRE(delta.has_value());
    CHECK(delta->from_rev == hello->server_rev);
    CHECK(delta->rev == game.rev);
    REQUIRE(delta->upserts.size() == 1);
    CHECK(delta->upserts[0].title == "Nowa");

    c.send(api::PingEvent{42});
    const auto pong = c.next<api::PongEvent>();
    REQUIRE(pong.has_value());
    CHECK(pong->t == 42);
}

TEST_CASE("Zdarzenia: ramka auth, brak auth w czasie 4000, ramka przed auth 1008, zly token 4001",
          "[fast][tls][events]") {
    Fixture f;
    const auto [who, token] = f.device("alice");
    WsClient ok;
    REQUIRE(ok.connect(f.private_ep()));
    ok.send(api::AuthEvent{token});
    const auto hello = ok.next<api::HelloEvent>();
    REQUIRE(hello.has_value());
    CHECK(hello->device_id == who.device.id);

    WsClient silent;
    REQUIRE(silent.connect(f.private_ep()));
    CHECK(silent.wait_close() == api::ws_close::auth_timeout);

    WsClient early;
    REQUIRE(early.connect(f.private_ep()));
    early.send(api::PingEvent{1});
    CHECK(early.wait_close() == api::ws_close::policy_violation);

    WsClient wrong;
    REQUIRE(wrong.connect(f.private_ep()));
    wrong.send(api::AuthEvent{"esa_" + std::string(43, 'Q')});
    CHECK(wrong.wait_close() == api::ws_close::unauthorized);
}

TEST_CASE("Zdarzenia: odnowienie tokenu daje nowy hello, token innego urzadzenia 1008",
          "[fast][tls][events]") {
    Fixture f;
    const auto [who, token] = f.device("alice");
    WsClient c;
    REQUIRE(c.connect(f.private_ep(), token));
    REQUIRE(c.next<api::HelloEvent>().has_value());
    f.clock += 1'000;
    c.send(api::AuthEvent{f.renew("alice")});
    const auto again = c.next<api::HelloEvent>();
    REQUIRE(again.has_value());
    CHECK(again->device_id == who.device.id);
    CHECK(again->token_expires_at == who.token_expires_at + 1'000);

    const auto [other, other_token] = f.device("bob");
    c.send(api::AuthEvent{other_token});
    CHECK(c.wait_close() == api::ws_close::policy_violation);
}

TEST_CASE("Zdarzenia: uniewaznione urzadzenie dostaje device.revoked i 4004, wylogowanie 4001",
          "[fast][tls][events]") {
    Fixture f;
    const auto [who, token] = f.device("alice");
    const auto [other, other_token] = f.device("bob");
    WsClient revoked;
    REQUIRE(revoked.connect(f.private_ep(), token));
    REQUIRE(revoked.next<api::HelloEvent>().has_value());
    WsClient logged_out;
    REQUIRE(logged_out.connect(f.private_ep(), other_token));
    REQUIRE(logged_out.next<api::HelloEvent>().has_value());
    {
        const std::lock_guard lock(f.hub.db_mutex());
        REQUIRE(f.auth.revoke_device(who.device.id).has_value());
        REQUIRE(f.auth.logout(other_token).has_value());
    }
    const auto event = revoked.next<api::DeviceRevokedEvent>();
    REQUIRE(event.has_value());
    CHECK(event->device_id == who.device.id);
    CHECK(revoked.wait_close() == api::ws_close::device_revoked);
    CHECK(logged_out.wait_close() == api::ws_close::unauthorized);
}

TEST_CASE("Zdarzenia: brak pong na dwa ping to 4008", "[fast][tls][events]") {
    EventsOptions e = fast_events();
    e.heartbeat = 150ms;
    Fixture f({}, e);
    const auto [who, token] = f.device("alice");
    WsClient c;
    REQUIRE(c.connect(f.private_ep(), token));
    int pings = 0;
    while (auto frame = c.read()) {
        pings += std::holds_alternative<api::PingEvent>(frame->data) ? 1 : 0;
    }
    CHECK(pings == 2);
    CHECK(c.close_code == api::ws_close::heartbeat_timeout);
}

TEST_CASE("Zdarzenia: ramka binarna 1003, za duza 1009, zly JSON 1002, zalew 1008, limit na urzadzenie 429",
          "[fast][tls][events]") {
    Fixture f({}, fast_events(), EventHubOptions{1, 128, 16, std::chrono::milliseconds(60'000)});
    const auto [a, a_token] = f.device("alice");
    const auto [b, b_token] = f.device("bob");
    const auto [c, c_token] = f.device("carol");
    const auto [d, d_token] = f.device("dave");

    WsClient binary;
    REQUIRE(binary.connect(f.private_ep(), a_token));
    REQUIRE(binary.next<api::HelloEvent>().has_value());
    WsClient second;
    CHECK_FALSE(second.connect(f.private_ep(), a_token));
    CHECK(second.http_status == 429);
    binary.ws->binary(true);
    binary.ws->write(asio::buffer(std::string("abc")));
    CHECK(binary.wait_close() == api::ws_close::unsupported_data);

    WsClient big;
    REQUIRE(big.connect(f.private_ep(), b_token));
    REQUIRE(big.next<api::HelloEvent>().has_value());
    big.send_text(std::string(api::kMaxClientFrame + 1, ' '));
    CHECK(big.wait_close() == api::ws_close::message_too_big);

    WsClient broken;
    REQUIRE(broken.connect(f.private_ep(), c_token));
    REQUIRE(broken.next<api::HelloEvent>().has_value());
    broken.send_text("{nie json");
    CHECK(broken.wait_close() == api::ws_close::protocol_error);

    WsClient flood;
    REQUIRE(flood.connect(f.private_ep(), d_token));
    REQUIRE(flood.next<api::HelloEvent>().has_value());
    for (int i = 0; i < 11; ++i) {
        flood.send(api::PingEvent{i});
    }
    CHECK(flood.wait_close() == api::ws_close::policy_violation);
}
