// Logika sieciowego API (ADR 0006, 0007): strefy, router, kontrole dyspozytora i trasy kont.
#include "es/crypto/hex.hpp"
#include "es/srv/http/http.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>

using namespace es::srv;
using namespace es::srv::http;
namespace ip = boost::asio::ip;
using es::api::NetworkZone;
using es::api::RouteId;

namespace {

// Hasło testowe z fikstury, nie dane logowania.
const std::string kHasloTestowe = "bardzo-dlugie-haslo";  // skipcq: SCT-A000

class FakeHasher final : public app::PasswordHasher {
public:
    std::string hash(std::string_view p) override { return "h:" + std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        return stored == "h:" + std::string(p);
    }
};

// Katalog tymczasowy magazynu grafik testu.
struct MediaDir {
    std::filesystem::path path;
    MediaDir() {
        std::random_device rd;
        path = std::filesystem::temp_directory_path() /
               ("es_media_test_" + std::to_string(rd()) + std::to_string(rd()));
    }
    MediaDir(const MediaDir&) = delete;
    MediaDir& operator=(const MediaDir&) = delete;
    ~MediaDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct Server {
    MediaDir media_dir;
    infra::Database db;
    infra::AccountStore store;
    FakeHasher hasher;
    app::UnixMs clock = 5'000'000;
    app::AuthService auth;
    infra::LibraryStore library_store;
    app::LibraryService library;
    infra::GameStore game_store;
    infra::MediaStore media_store;
    app::GameService games;
    app::MediaService media;
    Dispatcher dispatcher;

    static infra::Database migrated() {
        auto db = infra::Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(infra::migrate(*db, infra::server_migrations()).has_value());
        return std::move(*db);
    }

    Server()
        : db(migrated()),
          store(db),
          auth(store, hasher, app::AuthConfig{std::string(32, 'a')}, [this] { return clock; }),
          library_store(db),
          library(library_store),
          game_store(db),
          media_store(media_dir.path, db),
          games(library_store, game_store, media_store, app::GameConfig{}, [this] { return clock; }),
          media(media_store),
          dispatcher(
              auth, library, games, media,
              ServerIdentity{
                  std::string(32, 'a'), "Dom", "0.1.0", std::string(64, 'b'), {"emustart.lan", "127.0.0.1"}},
              [this] { return clock; }) {
        REQUIRE(auth.create_user("alice", kHasloTestowe, es::api::UserRole::user).has_value());
        REQUIRE(auth.create_user("admin", kHasloTestowe, es::api::UserRole::admin).has_value());
    }

    Response call(bhttp::verb verb, std::string target, std::string body = {}, std::string token = {},
                  NetworkZone zone = NetworkZone::private_) {
        Request req{verb, target, 11};
        req.set(bhttp::field::host, "emustart.lan:8443");
        if (!body.empty()) {
            req.set(bhttp::field::content_type, "application/json");
        }
        if (!token.empty()) {
            req.set(bhttp::field::authorization, "Bearer " + token);
        }
        req.body() = std::move(body);
        req.prepare_payload();
        return dispatcher.handle(req, Context{zone, "192.168.1.5"});
    }

    // Rejestracja przez kod z panelu i token dostępu: (device_token, access_token).
    std::pair<std::string, std::string> login(const std::string& who) {
        const auto user = store.find_user_by_login(who).value().value().first;
        const auto code = auth.create_enroll_code(user.id, "local:x").value();
        const Response enrolled = call(bhttp::verb::post, "/api/v1/devices/enroll",
                                       R"({"login":")" + who + R"(","password":")" + kHasloTestowe +
                                           R"(","device_name":"PC","enroll_code":")" + code.code + R"("})");
        REQUIRE(enrolled.result() == bhttp::status::ok);
        const auto device = es::api::parse_enroll_response(enrolled.body()).value();
        const Response token = call(bhttp::verb::post, "/api/v1/auth/token",
                                    R"({"device_token":")" + *device.device_token + R"("})");
        REQUIRE(token.result() == bhttp::status::ok);
        return {*device.device_token, es::api::parse_token_response(token.body()).value().access_token};
    }
};

}  // namespace

TEST_CASE("Strefy: adresy prywatne i publiczne (ADR 0007)", "[fast][http]") {
    for (const char* a : {"127.0.0.1", "::1", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.1",
                          "169.254.1.1", "100.64.0.1", "100.127.255.254", "fd00::1", "fc00::1", "fe80::1",
                          "fd7a:115c:a1e0::1", "::ffff:192.168.1.1"}) {
        INFO(a);
        CHECK(is_private_peer(ip::make_address(a)));
    }
    for (const char* a : {"8.8.8.8", "172.32.0.1", "100.128.0.1", "192.169.0.1", "2001:4860::8888",
                          "::ffff:8.8.8.8", "11.0.0.1"}) {
        INFO(a);
        CHECK_FALSE(is_private_peer(ip::make_address(a)));
    }
}

TEST_CASE("Router: prefiks, parametry i trasy doslowne przed parametrycznymi", "[fast][http]") {
    using es::api::HttpMethod;
    CHECK(match_route(HttpMethod::get, "/api/v1/info")->id == RouteId::getInfo);
    CHECK(match_route(HttpMethod::get, "/api/v1/devices/pending")->id == RouteId::listPendingDevices);
    const auto revoke = match_route(HttpMethod::delete_, "/api/v1/devices/42");
    REQUIRE(revoke.has_value());
    CHECK(revoke->id == RouteId::revokeMyDevice);
    CHECK(revoke->param("device_id") == "42");
    CHECK_FALSE(match_route(HttpMethod::get, "/info").has_value());
    CHECK_FALSE(match_route(HttpMethod::get, "/api/v1").has_value());
    CHECK_FALSE(match_route(HttpMethod::get, "/api/v1/admin/users").has_value());
    CHECK_FALSE(match_route(HttpMethod::post, "/api/v1/info").has_value());
    CHECK_FALSE(match_route(HttpMethod::delete_, "/api/v1/devices/").has_value());
}

TEST_CASE("Dyspozytor: Host, Origin, nieznane trasy i /admin przez siec", "[fast][http]") {
    Server s;
    Request req{bhttp::verb::get, "/api/v1/info", 11};
    req.set(bhttp::field::host, "evil.example");
    CHECK(s.dispatcher.handle(req, Context{}).result() == bhttp::status::bad_request);
    req.set(bhttp::field::host, "EmuStart.LAN");
    CHECK(s.dispatcher.handle(req, Context{}).result() == bhttp::status::ok);
    req.set(bhttp::field::origin, "https://evil.example");
    CHECK(s.dispatcher.handle(req, Context{}).result() == bhttp::status::forbidden);
    CHECK(s.call(bhttp::verb::get, "/api/v1/admin/users").result() == bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/nie-ma").result() == bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::patch, "/api/v1/info").result() == bhttp::status::not_found);
}

TEST_CASE("Dyspozytor: /info w strefie publicznej bez nazwy, wersji i odcisku (T-10)", "[fast][http]") {
    Server s;
    const auto priv = es::api::parse_server_info(s.call(bhttp::verb::get, "/api/v1/info").body()).value();
    CHECK(priv.name == "Dom");
    CHECK(priv.spki_sha256.has_value());
    const Response pub_res = s.call(bhttp::verb::get, "/api/v1/info", {}, {}, NetworkZone::public_);
    const auto pub = es::api::parse_server_info(pub_res.body()).value();
    CHECK(pub.zone == NetworkZone::public_);
    CHECK_FALSE(pub.name.has_value());
    CHECK_FALSE(pub.version.has_value());
    CHECK_FALSE(pub.spki_sha256.has_value());
}

TEST_CASE("Dyspozytor: limit tresci 413, tresc nie-JSON 415, zly JSON 400", "[fast][http]") {
    Server s;
    CHECK(s.call(bhttp::verb::post, "/api/v1/auth/token", std::string(2048, 'x')).result() ==
          bhttp::status::payload_too_large);
    Request req{bhttp::verb::post, "/api/v1/auth/token", 11};
    req.set(bhttp::field::host, "emustart.lan");
    req.set(bhttp::field::content_type, "text/plain");
    req.body() = "{}";
    req.prepare_payload();
    CHECK(s.dispatcher.handle(req, Context{}).result() == bhttp::status::unsupported_media_type);
    CHECK(s.call(bhttp::verb::post, "/api/v1/auth/token", "{zly").result() == bhttp::status::bad_request);
    CHECK(s.call(bhttp::verb::post, "/api/v1/auth/token", R"({"device_token":"x"})").result() ==
          bhttp::status::unprocessable_entity);
}

TEST_CASE("Dyspozytor: rejestracja, token, lista urzadzen, wylogowanie", "[fast][http]") {
    Server s;
    const auto [device_token, access] = s.login("alice");
    const Response devices = s.call(bhttp::verb::get, "/api/v1/devices", {}, access);
    REQUIRE(devices.result() == bhttp::status::ok);
    const auto list = es::api::parse_device_list(devices.body()).value();
    REQUIRE(list.items.size() == 1);
    CHECK(list.items[0].current);

    CHECK(s.call(bhttp::verb::get, "/api/v1/devices").result() == bhttp::status::unauthorized);
    CHECK(s.call(bhttp::verb::get, "/api/v1/devices").at(bhttp::field::www_authenticate) == "Bearer");
    CHECK(s.call(bhttp::verb::post, "/api/v1/auth/logout", {}, access).result() == bhttp::status::no_content);
    CHECK(s.call(bhttp::verb::get, "/api/v1/devices", {}, access).result() == bhttp::status::unauthorized);
}

TEST_CASE("Dyspozytor: rejestracja bez kodu 202, poll ze zlym sekretem 404, zatwierdzenie przez admina",
          "[fast][http]") {
    Server s;
    const auto [admin_device, admin_access] = s.login("admin");
    const Response pending =
        s.call(bhttp::verb::post, "/api/v1/devices/enroll",
               R"({"login":"alice","password":")" + kHasloTestowe + R"(","device_name":"TV"})");
    REQUIRE(pending.result() == bhttp::status::accepted);
    const auto p = es::api::parse_enroll_response(pending.body()).value();
    const std::string id = std::to_string(*p.enroll_id);
    CHECK(s.call(bhttp::verb::post, "/api/v1/devices/enroll/poll",
                 R"({"enroll_id":)" + id + R"(,"poll_secret":")" + std::string(43, 'A') + R"("})")
              .result() == bhttp::status::not_found);

    // Zwykły użytkownik nie zatwierdza; admin ze strefy publicznej też nie.
    const auto [user_device, user_access] = s.login("alice");
    CHECK(s.call(bhttp::verb::get, "/api/v1/devices/pending", {}, user_access).result() ==
          bhttp::status::forbidden);
    CHECK(s.call(bhttp::verb::get, "/api/v1/devices/pending", {}, admin_access, NetworkZone::public_)
              .result() == bhttp::status::forbidden);
    const Response list = s.call(bhttp::verb::get, "/api/v1/devices/pending", {}, admin_access);
    REQUIRE(list.result() == bhttp::status::ok);
    CHECK(es::api::parse_enroll_request_list(list.body()).value().items.size() == 1);
    CHECK(s.call(bhttp::verb::post, "/api/v1/devices/pending/" + id + "/decision", R"({"allow":true})",
                 admin_access)
              .result() == bhttp::status::no_content);
    const Response done = s.call(bhttp::verb::post, "/api/v1/devices/enroll/poll",
                                 R"({"enroll_id":)" + id + R"(,"poll_secret":")" + *p.poll_secret + R"("})");
    REQUIRE(done.result() == bhttp::status::ok);
    CHECK(es::api::parse_enroll_response(done.body()).value().device_token.has_value());
}

TEST_CASE("Dyspozytor: uniewaznienie tylko wlasnego urzadzenia", "[fast][http]") {
    Server s;
    const auto [alice_device, alice_access] = s.login("alice");
    const auto [admin_device, admin_access] = s.login("admin");
    const auto admin_list =
        es::api::parse_device_list(s.call(bhttp::verb::get, "/api/v1/devices", {}, admin_access).body())
            .value();
    const std::string admin_id = std::to_string(admin_list.items[0].id);
    CHECK(s.call(bhttp::verb::delete_, "/api/v1/devices/" + admin_id, {}, alice_access).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::delete_, "/api/v1/devices/0", {}, alice_access).result() ==
          bhttp::status::unprocessable_entity);
    CHECK(s.call(bhttp::verb::delete_, "/api/v1/devices/" + admin_id, {}, admin_access).result() ==
          bhttp::status::no_content);
    CHECK(s.call(bhttp::verb::get, "/api/v1/devices", {}, admin_access).result() ==
          bhttp::status::unauthorized);
}

TEST_CASE("Dyspozytor: GET /library - token, tryby zapytania, 400 i 422", "[fast][http][library]") {
    Server s;
    domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    REQUIRE(s.library_store.save_game(g).has_value());
    const auto [device_token, token] = s.login("alice");

    CHECK(s.call(bhttp::verb::get, "/api/v1/library").result() == bhttp::status::unauthorized);

    const Response ok = s.call(bhttp::verb::get, "/api/v1/library?limit=10", {}, token);
    REQUIRE(ok.result() == bhttp::status::ok);
    CHECK(ok[bhttp::field::cache_control] == "no-store");
    const auto page = es::api::parse_library_page(ok.body()).value();
    REQUIRE(page.upserts.size() == 1);
    CHECK(page.upserts[0].title == "Gra");
    CHECK(page.server_rev == page.rev);

    const auto delta = es::api::parse_library_page(
        s.call(bhttp::verb::get, "/api/v1/library?since=" + std::to_string(page.rev), {}, token).body());
    CHECK(delta.value().upserts.empty());

    CHECK(s.call(bhttp::verb::get, "/api/v1/library?since=1&cursor=d1", {}, token).result() ==
          bhttp::status::bad_request);
    CHECK(s.call(bhttp::verb::get, "/api/v1/library?bogus=1", {}, token).result() ==
          bhttp::status::bad_request);
    CHECK(s.call(bhttp::verb::get, "/api/v1/library?limit=0", {}, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/library?cursor=zzz", {}, token).result_int() == 422);
}

TEST_CASE("Dyspozytor: GET /games/{id} - ETag, If-None-Match 304, 404 i 422", "[fast][http][games]") {
    Server s;
    domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = s.library_store.save_game(g).value();
    REQUIRE(s.games.save_description(game.id, es::api::DescriptionSource::manual, "pl", "<p>Opis</p>")
                .has_value());
    const auto [device_token, token] = s.login("alice");
    const std::string path = "/api/v1/games/" + std::to_string(game.id);

    CHECK(s.call(bhttp::verb::get, path).result() == bhttp::status::unauthorized);
    const Response ok = s.call(bhttp::verb::get, path, {}, token);
    REQUIRE(ok.result() == bhttp::status::ok);
    CHECK(ok[bhttp::field::cache_control] == "no-cache");
    const std::string etag(ok[bhttp::field::etag]);
    CHECK(etag.size() == 66);
    const auto details = es::api::parse_game_details(ok.body()).value();
    CHECK(details.description->blocks.at(0).spans.at(0).t == "Opis");

    Request again{bhttp::verb::get, path, 11};
    again.set(bhttp::field::host, "emustart.lan");
    again.set(bhttp::field::authorization, "Bearer " + token);
    again.set(bhttp::field::if_none_match, "\"inny\", W/" + etag);
    const Response cached = s.dispatcher.handle(again, Context{NetworkZone::private_, "192.168.1.5"});
    CHECK(cached.result() == bhttp::status::not_modified);
    CHECK(cached.body().empty());

    REQUIRE(s.games.save_description(game.id, es::api::DescriptionSource::manual, "pl", "Nowy").has_value());
    CHECK(s.dispatcher.handle(again, Context{NetworkZone::private_, "192.168.1.5"}).result() ==
          bhttp::status::ok);

    CHECK(s.call(bhttp::verb::get, "/api/v1/games/999", {}, token).result() == bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/games/0", {}, token).result_int() == 422);
}

TEST_CASE("Dyspozytor: GET /media/{sha256} - bajty wariantu, naglowki, 304, 404, 422, 429",
          "[fast][http][media]") {
    Server s;
    infra::ReencodedImage img;
    img.source_sha256 = es::crypto::sha256(std::string("zrodlo"));
    img.mime = "image/png";
    img.w = 10;
    img.h = 10;
    const std::string png = "\x89PNG-ponownie-zakodowany";
    img.variants.push_back(infra::ReencodedVariant{es::api::MediaVariant::orig, {png.begin(), png.end()}});
    const auto media_id = s.media_store.add(img).value();
    domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = s.library_store.save_game(g).value();
    REQUIRE(
        s.media_store.link(game.id, es::api::MediaKind::cover, media_id, es::api::MediaSource::manual, true)
            .has_value());
    const auto [device_token, token] = s.login("alice");
    const std::string hex = es::crypto::to_hex(img.source_sha256);

    const Response ok = s.call(bhttp::verb::get, "/api/v1/media/" + hex, {}, token);
    REQUIRE(ok.result() == bhttp::status::ok);
    CHECK(ok.body() == png);
    CHECK(ok[bhttp::field::content_type] == "image/png");
    CHECK(ok["X-Content-Type-Options"] == "nosniff");
    CHECK(ok[bhttp::field::cache_control] == "private, max-age=31536000, immutable");
    const std::string etag(ok[bhttp::field::etag]);
    CHECK(etag == "\"" + es::crypto::to_hex(es::crypto::sha256(png)) + "\"");

    Request again{bhttp::verb::get, "/api/v1/media/" + hex + "?v=orig", 11};
    again.set(bhttp::field::host, "emustart.lan");
    again.set(bhttp::field::authorization, "Bearer " + token);
    again.set(bhttp::field::if_none_match, etag);
    CHECK(s.dispatcher.handle(again, Context{NetworkZone::private_, "192.168.1.5"}).result() ==
          bhttp::status::not_modified);

    // Szczegóły gry zawierają grafikę.
    const auto details = es::api::parse_game_details(
        s.call(bhttp::verb::get, "/api/v1/games/" + std::to_string(game.id), {}, token).body());
    REQUIRE(details.value().media.size() == 1);
    CHECK(details.value().media[0].sha256 == hex);

    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + hex + "?v=w1920", {}, token).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + std::string(64, 'a'), {}, token).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + std::string(64, 'A'), {}, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + hex + "?v=duzy", {}, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + hex + "?x=1", {}, token).result_int() == 400);

    int limited = 0;
    for (int i = 0; i < 600; ++i) {
        limited += s.call(bhttp::verb::get, "/api/v1/media/" + hex, {}, token).result() ==
                           bhttp::status::too_many_requests
                       ? 1
                       : 0;
    }
    CHECK(limited > 0);
    s.clock += 60'000;  // nowa minuta
    CHECK(s.call(bhttp::verb::get, "/api/v1/media/" + hex, {}, token).result() == bhttp::status::ok);
}
