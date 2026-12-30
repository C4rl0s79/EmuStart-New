// Logika sieciowego API (ADR 0006, 0007): strefy, router, kontrole dyspozytora i trasy kont.
#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/http/admin.hpp"
#include "es/srv/http/http.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>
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
    infra::ContentStore content_store;
    app::PackageService packages;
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
          content_store(media_dir.path / "store", db),
          packages(content_store),
          dispatcher(
              auth, library, games, media, packages,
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
    REQUIRE(s.library_store.save_game(g, "5").has_value());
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

TEST_CASE("Dyspozytor 8-11: GET /library/releases - token, wydania, zle zapytanie", "[fast][http][library]") {
    Server s;
    domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto main = s.library_store.save_game(g, "5").value();
    g.title = "Das Spiel";
    const auto other = s.library_store.save_game(g, "6").value();
    REQUIRE(s.db.execute("UPDATE games SET source = 'emu'").has_value());
    REQUIRE(s.db.execute("UPDATE game_ext_ids SET source = 'emu', ext_id = 'snes:000000000000000' || ext_id")
                .has_value());
    auto up = s.db.prepare("UPDATE games SET main_id = ?1 WHERE id = ?2");
    REQUIRE(up.has_value());
    REQUIRE(up->bind_int(1, main.id).has_value());
    REQUIRE(up->bind_int(2, other.id).has_value());
    REQUIRE(up->step().has_value());
    const auto [device_token, token] = s.login("alice");

    CHECK(s.call(bhttp::verb::get, "/api/v1/library/releases").result() == bhttp::status::unauthorized);
    const Response ok = s.call(bhttp::verb::get, "/api/v1/library/releases?since=0", {}, token);
    REQUIRE(ok.result() == bhttp::status::ok);
    const auto page = es::api::parse_release_page(ok.body()).value();
    REQUIRE(page.items.size() == 1);
    CHECK(page.items[0].id == "emu:snes:0000000000000006");
    CHECK(page.items[0].main == "emu:snes:0000000000000005");
    CHECK(page.items[0].title == "Das Spiel");
    CHECK(s.call(bhttp::verb::get, "/api/v1/library/releases?since=x", {}, token).result_int() >= 400);
}

TEST_CASE("Dyspozytor: GET /games/{id} - ETag, If-None-Match 304, 404 i 422", "[fast][http][games]") {
    Server s;
    domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = s.library_store.save_game(g, "7").value();
    REQUIRE(s.games.save_description(game.id, es::api::DescriptionSource::manual, "pl", "<p>Opis</p>")
                .has_value());
    const auto [device_token, token] = s.login("alice");
    const std::string path = "/api/v1/games/" + game.key;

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

    CHECK(s.call(bhttp::verb::get, "/api/v1/games/gog:999", {}, token).result() == bhttp::status::not_found);
    // 5c-29: numer wewnętrzny serwera nie jest kluczem gry.
    CHECK(s.call(bhttp::verb::get, "/api/v1/games/" + std::to_string(game.id), {}, token).result_int() ==
          422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/games/gog:0", {}, token).result_int() == 422);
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
    const auto game = s.library_store.save_game(g, "7").value();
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
    const auto details =
        es::api::parse_game_details(s.call(bhttp::verb::get, "/api/v1/games/" + game.key, {}, token).body());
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

namespace {

namespace mf = es::manifest;

// Pakiet `gog:7` z dwiema wersjami: v1 (chunk "alpha-bajty") i v2 (chunk "gamma-bajty", bieżąca).
struct Published {
    std::string v1_index;
    std::string v2_index;
    std::string v2_manifest;
    es::srv::domain::Id v2 = 0;
};

Published publish(Server& s) {
    const auto version = [&](const std::string& piece, const std::string& label) {
        const es::crypto::Sha256Digest sha = es::crypto::sha256(piece);
        const mf::Chunk c{sha, 0, piece.size(), piece.size(), es::api::ChunkCompression::none};
        REQUIRE(
            s.content_store.put_chunk(c, std::vector<std::uint8_t>(piece.begin(), piece.end())).has_value());
        mf::File f;
        f.path = "a.bin";
        f.size = piece.size();
        f.sha256 = sha;
        f.chunks = {c};
        const auto m = mf::make_manifest(mf::Unit{es::api::UnitKind::depot, "u"}, {f});
        REQUIRE(m.has_value());
        const std::string mbytes = mf::serialize(*m);
        REQUIRE(s.content_store.put_manifest(mbytes).has_value());
        mf::EsIndex x;
        x.package_kind = es::api::PackageKind::gog_game;
        x.package_id = "gog:7";
        x.release_label = label;
        x.source_type = es::api::ReleaseSourceType::gog_build;
        x.source_fields["build_id"] = "1";
        x.install_dir = "Gra";
        x.units = {mf::describe_unit(*m, mbytes)};
        const std::string ibytes = mf::serialize(x);
        const auto id = s.content_store.stage_version(ibytes, "gog:7", "Gra", s.clock).value();
        REQUIRE(s.content_store.commit_version(id, s.clock, 60'000).has_value());  // okres łaski 1 min
        return std::tuple{es::crypto::to_hex(mf::document_hash(ibytes)),
                          es::crypto::to_hex(mf::document_hash(mbytes)), id};
    };
    Published p;
    p.v1_index = std::get<0>(version("alpha-bajty", "1"));
    const auto [i2, m2, id2] = version("gamma-bajty", "2");
    p.v2_index = i2;
    p.v2_manifest = m2;
    p.v2 = id2;
    return p;
}

Request get_with(const std::string& target, const std::string& token, bhttp::field field,
                 const std::string& value) {
    Request req{bhttp::verb::get, target, 11};
    req.set(bhttp::field::host, "emustart.lan");
    req.set(bhttp::field::authorization, "Bearer " + token);
    req.set(field, value);
    return req;
}

}  // namespace

TEST_CASE("Dyspozytor: GET /packages/{pkg}/index i /manifests/{sha256} - ETag, 304, 404, 422, %3A",
          "[fast][http][packages]") {
    Server s;
    const Published p = publish(s);
    const auto [device_token, token] = s.login("alice");

    const Response idx = s.call(bhttp::verb::get, "/api/v1/packages/gog:7/index", {}, token);
    REQUIRE(idx.result() == bhttp::status::ok);
    CHECK(idx[bhttp::field::etag] == "\"" + p.v2_index + "\"");
    CHECK(idx["X-Es-Index-Sha256"] == p.v2_index);
    CHECK(idx[bhttp::field::cache_control] == "no-cache");
    CHECK(es::crypto::to_hex(es::crypto::sha256(idx.body())) == p.v2_index);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog%3A7/index", {}, token).body() == idx.body());
    const Context ctx{NetworkZone::private_, "192.168.1.5"};
    CHECK(s.dispatcher
              .handle(get_with("/api/v1/packages/gog:7/index", token, bhttp::field::if_none_match,
                               "\"" + p.v2_index + "\""),
                      ctx)
              .result() == bhttp::status::not_modified);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog:8/index", {}, token).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog:x/index", {}, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog%3/index", {}, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog:7/index").result_int() == 401);

    const Response man = s.call(bhttp::verb::get, "/api/v1/manifests/" + p.v2_manifest, {}, token);
    REQUIRE(man.result() == bhttp::status::ok);
    CHECK(es::crypto::to_hex(es::crypto::sha256(man.body())) == p.v2_manifest);
    CHECK(man[bhttp::field::cache_control] == "private, max-age=31536000, immutable");
    CHECK(s.call(bhttp::verb::get, "/api/v1/manifests/" + std::string(64, 'a'), {}, token).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/manifests/xyz", {}, token).result_int() == 422);
}

TEST_CASE(
    "Dyspozytor: GET chunka - 200, Range 206 i 416, 404 chunk_not_in_version, 410 po revoke now (R3-13)",
    "[fast][http][packages]") {
    Server s;
    const Published p = publish(s);
    const auto [device_token, token] = s.login("alice");
    const std::string gamma = es::crypto::to_hex(es::crypto::sha256(std::string("gamma-bajty")));
    const std::string alpha = es::crypto::to_hex(es::crypto::sha256(std::string("alpha-bajty")));
    const std::string v2 = "/api/v1/packages/gog:7/v/" + p.v2_index + "/chunks/";
    const std::string v1 = "/api/v1/packages/gog:7/v/" + p.v1_index + "/chunks/";

    const Response ok = s.call(bhttp::verb::get, v2 + gamma, {}, token);
    REQUIRE(ok.result() == bhttp::status::ok);
    CHECK(ok.body() == "gamma-bajty");
    CHECK(ok["X-Es-Chunk-Comp"] == "none");
    CHECK(ok["X-Es-Chunk-Size"] == "11");
    CHECK(ok[bhttp::field::accept_ranges] == "bytes");

    const Context ctx{NetworkZone::private_, "192.168.1.5"};
    const Response part =
        s.dispatcher.handle(get_with(v2 + gamma, token, bhttp::field::range, "bytes=6-"), ctx);
    REQUIRE(part.result() == bhttp::status::partial_content);
    CHECK(part.body() == "bajty");
    CHECK(part[bhttp::field::content_range] == "bytes 6-10/11");
    CHECK(s.dispatcher.handle(get_with(v2 + gamma, token, bhttp::field::range, "bytes=-3"), ctx).body() ==
          "jty");
    const Response bad =
        s.dispatcher.handle(get_with(v2 + gamma, token, bhttp::field::range, "bytes=11-"), ctx);
    CHECK(bad.result_int() == 416);
    CHECK(bad[bhttp::field::content_range] == "bytes */11");
    CHECK(s.dispatcher.handle(get_with(v2 + gamma, token, bhttp::field::range, "bytes=0-1,3-4"), ctx)
              .result_int() == 416);

    // Chunk innej wersji i nieznany pakiet.
    CHECK(es::api::parse_problem(s.call(bhttp::verb::get, v2 + alpha, {}, token).body()).value().code ==
          es::api::ErrorCode::chunk_not_in_version);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog:8/v/" + p.v2_index + "/chunks/" + gamma, {}, token)
              .result() == bhttp::status::not_found);
    // Poprzednia wersja jest jeszcze w okresie łaski; po nim 410.
    CHECK(s.call(bhttp::verb::get, v1 + alpha, {}, token).result() == bhttp::status::ok);
    s.clock += 60'000;
    CHECK(s.call(bhttp::verb::get, v1 + alpha, {}, token).result_int() == 410);
    s.clock -= 60'000;

    // revoke now: 410 od razu, poprzednia wersja znów bieżąca.
    REQUIRE(s.content_store.revoke_now(p.v2, s.clock).has_value());
    const Response gone = s.call(bhttp::verb::get, v2 + gamma, {}, token);
    CHECK(gone.result_int() == 410);
    CHECK(es::api::parse_problem(gone.body()).value().code == es::api::ErrorCode::version_gone);
    CHECK(s.call(bhttp::verb::get, "/api/v1/packages/gog:7/index", {}, token)["X-Es-Index-Sha256"] ==
          p.v1_index);
}

TEST_CASE("Dyspozytor: POST /updates/check - changed, gone, 422 duplikatu, 429", "[fast][http][packages]") {
    Server s;
    const Published p = publish(s);
    const auto [device_token, token] = s.login("alice");
    const auto body = [](const std::string& items) { return R"({"items":[)" + items + "]}"; };
    const auto item = [](const std::string& pkg, const std::string& sha) {
        return R"({"package":")" + pkg + R"(","index_sha256":")" + sha + R"("})";
    };

    const Response r = s.call(bhttp::verb::post, "/api/v1/updates/check",
                              body(item("gog:7", p.v1_index) + "," + item("gog:9", p.v1_index)), token);
    REQUIRE(r.result() == bhttp::status::ok);
    CHECK(r[bhttp::field::cache_control] == "no-store");
    const auto res = es::api::parse_update_check_response(r.body()).value();
    CHECK(res.changed == std::vector<es::api::PackageVersionRef>{{"gog:7", p.v2_index}});
    CHECK(res.gone == std::vector<std::string>{"gog:9"});

    CHECK(s.call(bhttp::verb::post, "/api/v1/updates/check",
                 body(item("gog:7", p.v1_index) + "," + item("gog:7", p.v2_index)), token)
              .result_int() == 422);

    int limited = 0;
    for (int i = 0; i < 12; ++i) {
        limited += s.call(bhttp::verb::post, "/api/v1/updates/check", body(item("gog:7", p.v2_index)), token)
                       .result_int() == 429;
    }
    CHECK(limited == 2);  // 12 na minutę, dwa żądania wyżej też się liczą
}

TEST_CASE("Panel lokalny: AdminDispatcher - kody bledow, limity, sekret bez wartosci w odpowiedzi",
          "[fast][http][admin]") {
    Server s;
    std::filesystem::create_directories(s.media_dir.path);
    auto secrets = infra::SecretStore::open(s.media_dir.path / "secrets.bin").value();
    infra::JobStore jobs(s.db);
    app::AdminService admin(s.store, s.auth, secrets, jobs,
                            app::AdminConfig{std::string(32, 'a'),
                                             std::string(64, 'b'),
                                             [](std::string_view) { return std::string("esn-enroll:?"); },
                                             {es::api::ServerJobKind::gc}},
                            [&s] { return s.clock; });
    AdminDispatcher d(admin);
    const auto call = [&d](bhttp::verb verb, const std::string& target, const std::string& body = {},
                           bool json = true) {
        Request req{verb, target, 11};
        if (!body.empty() && json) {
            req.set(bhttp::field::content_type, "application/json");
        }
        req.body() = body;
        req.prepare_payload();
        return d.handle(req, "local:S-1-5-21-1");
    };
    CHECK(call(bhttp::verb::get, "/api/v1/admin/users").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/gog/status").result() == bhttp::status::not_found);
    CHECK(call(bhttp::verb::get, "/api/v1/devices").result() == bhttp::status::not_found);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/users", std::string(5000, 'x')).result_int() == 413);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/users", "{}", false).result_int() == 415);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/users", "{}").result_int() == 422);
    CHECK(call(bhttp::verb::patch, "/api/v1/admin/users/0", R"({"disabled":true})").result_int() == 422);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/devices?state=zly").result_int() == 422);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/devices?x=1").result_int() == 400);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/users?x=1").result_int() == 400);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/devices?user_id=1&state=active").result() ==
          bhttp::status::ok);
    CHECK(call(bhttp::verb::put, "/api/v1/admin/secrets/gog_token", R"({"value":"x"})").result() ==
          bhttp::status::not_found);

    const std::string secret = "sekretna-wartosc-testowa";  // skipcq: SCT-A000
    CHECK(call(bhttp::verb::put, "/api/v1/admin/secrets/github_token", R"({"value":")" + secret + R"("})")
              .result() == bhttp::status::no_content);
    const Response list = call(bhttp::verb::get, "/api/v1/admin/secrets");
    CHECK(list.body().find(secret) == std::string::npos);
    CHECK(list.body().find(R"("name":"github_token","set":true)") != std::string::npos);
    const Response bad = call(bhttp::verb::put, "/api/v1/admin/secrets/github_token",
                              R"({"value":"a\u0001)" + secret + R"("})");
    CHECK(bad.result_int() == 422);
    CHECK(bad.body().find(secret) == std::string::npos);  // błąd walidacji nie powtarza wartości
}

TEST_CASE("Panel lokalny: AdminDispatcher - logo gry GOG (5c-27): obraz, 404 bez grafik, 422 zly id",
          "[fast][http][admin][media]") {
    Server s;
    std::filesystem::create_directories(s.media_dir.path);
    auto secrets = infra::SecretStore::open(s.media_dir.path / "secrets.bin").value();
    infra::JobStore jobs(s.db);
    app::AdminService admin(s.store, s.auth, secrets, jobs,
                            app::AdminConfig{std::string(32, 'a'),
                                             std::string(64, 'b'),
                                             [](std::string_view) { return std::string("esn-enroll:?"); },
                                             {es::api::ServerJobKind::gc}},
                            [&s] { return s.clock; });
    AdminDispatcher d(admin, nullptr, nullptr, nullptr, &s.media);
    const auto get = [&d](const std::string& target) {
        Request req{bhttp::verb::get, target, 11};
        return d.handle(req, "local:S-1-5-21-1");
    };
    CHECK(get("/api/v1/admin/gog/games/1207658924/logo").result_int() == 404);
    CHECK(get("/api/v1/admin/gog/games/12a/logo").result_int() == 422);
    infra::ReencodedImage img;
    img.source_sha256 = es::crypto::sha256(std::string("logo"));
    img.mime = "image/png";
    img.w = 4;
    img.h = 2;
    const std::string png = "PNG";
    img.variants.push_back(infra::ReencodedVariant{es::api::MediaVariant::orig, {png.begin(), png.end()}});
    const auto id = s.media_store.add(img);
    REQUIRE(id.has_value());
    auto ins = s.db.prepare(
        "INSERT INTO gog_media(product_id, kind, url, media_id) VALUES('1207658924', 'logo', 'u', ?1)");
    REQUIRE(ins.has_value());
    REQUIRE(ins->bind_int(1, *id).has_value());
    REQUIRE(ins->step().has_value());
    const Response logo = get("/api/v1/admin/gog/games/1207658924/logo");
    CHECK(logo.result_int() == 200);
    CHECK(logo[bhttp::field::content_type] == "image/png");
    CHECK(logo.body() == "PNG");
}

TEST_CASE("Panel lokalny: AdminDispatcher - logowanie GOG, status, odlaczenie", "[fast][http][admin][gog]") {
    Server s;
    std::filesystem::create_directories(s.media_dir.path);
    auto secrets = infra::SecretStore::open(s.media_dir.path / "secrets.bin").value();
    infra::JobStore jobs(s.db);
    app::AdminService admin(s.store, s.auth, secrets, jobs,
                            app::AdminConfig{std::string(32, 'a'),
                                             std::string(64, 'b'),
                                             [](std::string_view) { return std::string("esn-enroll:?"); },
                                             {}},
                            [&s] { return s.clock; });
    int requests = 0;
    const es::srv::gog::GogTransport transport =
        [&requests](const es::net::PublicRequest&) -> es::net::NetResult<es::net::Response> {
        ++requests;
        es::net::Response r{bhttp::status::ok, 11};
        r.body() = R"({"access_token":"a1","refresh_token":"r1","expires_in":3600,"user_id":"42"})";
        return r;
    };
    es::srv::gog::GogAuth gog(s.db, secrets, transport, [&s] { return s.clock; });
    es::srv::gog::GogApi gog_api(gog, transport);
    es::srv::gog::GogSync sync(s.db, gog, gog_api, jobs, [&s] { return s.clock; });
    AdminDispatcher d(admin, &gog, &sync);
    const auto call = [&d](bhttp::verb verb, const std::string& target, const std::string& body = {}) {
        Request req{verb, target, 11};
        if (!body.empty()) {
            req.set(bhttp::field::content_type, "application/json");
        }
        req.body() = body;
        req.prepare_payload();
        return d.handle(req, "local:S-1-5-21-1");
    };
    CHECK(
        call(bhttp::verb::put, "/api/v1/admin/secrets/gog_client_secret", R"({"value":"x"})").result_int() ==
        404);  // danych programu Galaxy nie ma na liście sekretów
    CHECK(
        call(bhttp::verb::post, "/api/v1/admin/gog/sync", R"({"job":"gog_library_refresh"})").result_int() ==
        409);  // konto niepołączone
    CHECK(call(bhttp::verb::post, "/api/v1/admin/gog/login/start", "{}").result_int() == 413);  // treść 0
    const Response started = call(bhttp::verb::post, "/api/v1/admin/gog/login/start");
    REQUIRE(started.result() == bhttp::status::ok);
    const auto st = es::api::parse_gog_login_start(started.body()).value();

    CHECK(
        call(bhttp::verb::post, "/api/v1/admin/gog/login/finish", R"({"login_id":")" + st.login_id + R"("})")
            .result_int() == 422);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/gog/login/finish",
               R"({"login_id":"AAAAAAAAAAAAAAAAAAAAAA","code":"abc"})")
              .result_int() == 404);
    const Response done = call(bhttp::verb::post, "/api/v1/admin/gog/login/finish",
                               R"({"login_id":")" + st.login_id +
                                   R"(","redirect_url":"https://embed.gog.com/on_login_success?code=abc"})");
    REQUIRE(done.result() == bhttp::status::ok);
    CHECK(done.body().find("a1") == std::string::npos);
    CHECK(es::api::parse_gog_status(done.body()).value().state == es::api::GogAccountState::connected);
    CHECK(requests == 1);

    const Response status = call(bhttp::verb::get, "/api/v1/admin/gog/status");
    REQUIRE(status.result() == bhttp::status::ok);
    CHECK(es::api::parse_gog_status(status.body()).value().gog_user_id == "42");
    CHECK(call(bhttp::verb::post, "/api/v1/admin/gog/sync", R"({"job":"gc"})").result_int() == 422);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/gog/sync", R"({"job":"gog_check","product_ids":["7"]})")
              .result_int() == 422);  // gry nie ma wśród posiadanych
    // Akcje na pojedynczej grze (`POST /admin/gog/games/{id}/{action}`).
    const auto game = [&call](const std::string& tail, const std::string& body = {}) {
        return call(bhttp::verb::post, "/api/v1/admin/gog/games/" + tail, body).result_int();
    };
    CHECK(game("abc/check") == 422);
    CHECK(game("7/zrob") == 422);
    CHECK(game("7/check") == 404);  // gry nie ma wśród posiadanych
    REQUIRE(
        s.db.execute("INSERT INTO gog_products(product_id, kind, owned) VALUES('7', 'game', 1)").has_value());
    CHECK(game("7/check") == 409);  // brak magazynu GOG
    sync.set_ingest_ready([] { return true; });
    sync.set_content(&s.content_store);
    CHECK(game("7/check", "{}") == 413);
    CHECK(game("7/check") == 202);
    CHECK(game("7/repair") == 409);  // gra nie jest pobrana
    CHECK(game("7/delete") == 204);
    // 5c-12: extras - lista i decyzja administratora (`PUT /admin/gog/games/{id}/extras/{extra}`).
    REQUIRE(s.db.execute("INSERT INTO gog_extras(product_id, extra_id, name, type, size, class, decision) "
                         "VALUES('7', '5', 'Legacy 1.0', 'goodies', 1, 'goodies', 'pending')")
                .has_value());
    const Response extras = call(bhttp::verb::get, "/api/v1/admin/gog/extras");
    REQUIRE(extras.result() == bhttp::status::ok);
    CHECK(es::api::parse_gog_extra_list(extras.body()).value().items.at(0).decision ==
          es::api::ExtrasDecision::pending);
    const auto decide = [&call](const std::string& tail, const std::string& body) {
        return call(bhttp::verb::put, "/api/v1/admin/gog/games/" + tail, body).result_int();
    };
    CHECK(decide("x/extras/5", R"({"download":true})") == 422);
    CHECK(decide("7/extras/a", R"({"download":true})") == 422);
    CHECK(decide("7/extras/5", R"({"download":"tak"})") == 422);
    CHECK(decide("7/extras/9", R"({"download":true})") == 404);
    CHECK(decide("7/extras/5", R"({"download":false})") == 204);
    CHECK(es::api::parse_gog_extra_list(call(bhttp::verb::get, "/api/v1/admin/gog/extras").body())
              .value()
              .items.at(0)
              .decision == es::api::ExtrasDecision::exclude_admin);
    const Response queued =
        call(bhttp::verb::post, "/api/v1/admin/gog/sync", R"({"job":"gog_library_refresh"})");
    REQUIRE(queued.result() == bhttp::status::accepted);
    const auto job_id = es::api::parse_jobs_created(queued.body()).value().job_ids.at(0);
    CHECK(call(bhttp::verb::delete_, "/api/v1/admin/gog/account").result_int() == 204);
    CHECK(jobs.find(job_id).value()->state == es::api::ServerJobState::cancelled);  // odłączenie anuluje
    CHECK(
        es::api::parse_gog_status(call(bhttp::verb::get, "/api/v1/admin/gog/status").body()).value().state ==
        es::api::GogAccountState::disconnected);
}

TEST_CASE("Panel lokalny: AdminDispatcher - zadania i ustawienia", "[fast][http][admin]") {
    Server s;
    std::filesystem::create_directories(s.media_dir.path);
    auto secrets = infra::SecretStore::open(s.media_dir.path / "secrets.bin").value();
    infra::JobStore jobs(s.db);
    app::AdminService admin(s.store, s.auth, secrets, jobs,
                            app::AdminConfig{std::string(32, 'a'),
                                             std::string(64, 'b'),
                                             [](std::string_view) { return std::string("esn-enroll:?"); },
                                             {es::api::ServerJobKind::gc}},
                            [&s] { return s.clock; });
    AdminDispatcher d(admin);
    const auto call = [&d](bhttp::verb verb, const std::string& target, const std::string& body = {}) {
        Request req{verb, target, 11};
        if (!body.empty()) {
            req.set(bhttp::field::content_type, "application/json");
        }
        req.body() = body;
        req.prepare_payload();
        return d.handle(req, "local:S-1-5-21-1");
    };
    CHECK(call(bhttp::verb::get, "/api/v1/admin/emulators").result_int() == 404);  // bez katalogu emulatorów
    {
        infra::ContentStore content(s.media_dir.path / "store", s.db);
        const emu::EmulatorCatalog catalog;
        emu::EmulatorAdmin emulators(s.db, content, jobs, catalog, s.media_dir.path, [] { return 1; });
        d.set_emulators(&emulators);
        CHECK(call(bhttp::verb::get, "/api/v1/admin/emulators").body() == R"({"items":[]})");
        const std::string rel = "/api/v1/admin/emulators/pcsx2/releases/";
        const std::string sha = R"({"expected_sha256":")" + std::string(64, 'a') + "\"}";
        CHECK(call(bhttp::verb::post, rel + "7/approve", sha).result_int() == 404);
        CHECK(call(bhttp::verb::post, rel + "7/approve", R"({"expected_sha256":"zly"})").result_int() == 422);
        CHECK(call(bhttp::verb::post, rel + "x/reject").result_int() == 422);
        CHECK(call(bhttp::verb::post, rel + "7/inne").result_int() == 404);
        CHECK(call(bhttp::verb::post, "/api/v1/admin/emulators/cores/fbneo/update").result_int() == 404);
        CHECK(call(bhttp::verb::get, "/api/v1/admin/bios").body() == R"({"folder":null,"items":[]})");
        CHECK(call(bhttp::verb::put, "/api/v1/admin/bios/folder", R"({"path":null})").result_int() == 204);
        CHECK(call(bhttp::verb::put, "/api/v1/admin/bios/folder", R"({"path":"Q:\\nie\\ma"})").result_int() ==
              422);
        d.set_emulators(nullptr);
    }
    CHECK(call(bhttp::verb::get, "/api/v1/admin/unused").result_int() == 404);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/unused/delete").result_int() == 404);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/backup").result_int() == 404);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/backup").result_int() == 404);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs", R"({"kind":"gc"})").result() ==
          bhttp::status::accepted);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs", R"({"kind":"gc"})").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/jobs?kind=gc").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/jobs?kind=zly").result_int() == 422);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/jobs/1").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs/1/stop").result_int() == 422);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs/1/resume").result_int() == 409);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs/1/pause").result() == bhttp::status::accepted);
    CHECK(call(bhttp::verb::post, "/api/v1/admin/jobs/1/pause", "{}").result_int() == 413);
    CHECK(call(bhttp::verb::delete_, "/api/v1/admin/jobs?cancel_queued=1").result() ==
          bhttp::status::no_content);
    // Ostatnie zakończone zadanie okresowe (bez celu) zostaje: z niego harmonogram liczy termin (5d-7).
    CHECK(call(bhttp::verb::get, "/api/v1/admin/jobs/1").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::delete_, "/api/v1/admin/jobs?bad=1").result() == bhttp::status::bad_request);
    CHECK(call(bhttp::verb::get, "/api/v1/admin/settings").result() == bhttp::status::ok);
    CHECK(call(bhttp::verb::patch, "/api/v1/admin/settings", R"({"gog.check_interval":3})").result() ==
          bhttp::status::ok);
    CHECK(call(bhttp::verb::patch, "/api/v1/admin/settings", R"({"public.enabled":1})").result_int() == 422);
}

TEST_CASE("R3-15: /updates/check - tresc ponad 256 KiB to 413, 1001 pozycji to 422, zly sha256 to 422",
          "[fast][http][packages]") {
    Server s;
    const auto [device_token, token] = s.login("alice");
    const std::string sha(64, 'a');
    const auto item = [&sha](int i) {
        return R"({"package":"gog:)" + std::to_string(i) + R"(","index_sha256":")" + sha + R"("})";
    };
    std::string many = R"({"items":[)";
    for (int i = 1; i <= 1001; ++i) {
        many += (i == 1 ? "" : ",") + item(i);
    }
    many += "]}";
    REQUIRE(many.size() < 262144);
    CHECK(s.call(bhttp::verb::post, "/api/v1/updates/check", many, token).result_int() == 422);
    CHECK(s.call(bhttp::verb::post, "/api/v1/updates/check", std::string(262145, ' '), token).result_int() ==
          413);
    CHECK(s.call(bhttp::verb::post, "/api/v1/updates/check",
                 R"({"items":[{"package":"gog:1","index_sha256":"zly"}]})", token)
              .result_int() == 422);
}

TEST_CASE("API 6b-6: runtime/packages (RuntimeSet/ETag), games/runtime?variant, me/variant i me/preferences",
          "[fast][http]") {
    Server s;
    const auto [dev_tok, token] = s.login("alice");
    (void)dev_tok;

    // Włączamy emu_db w Dispatcherze i zasilamy minimalny katalog w s.db.
    Dispatcher rt_disp(
        s.auth, s.library, s.games, s.media, s.packages,
        ServerIdentity{
            std::string(32, 'a'), "Dom", "0.1.0", std::string(64, 'b'), {"emustart.lan", "127.0.0.1"}},
        [&s] { return s.clock; }, &s.db);
    REQUIRE(
        s.db.execute("INSERT INTO systems(id, name, exts) VALUES('nes', 'NES', 'nes,zip,7z')").has_value());
    REQUIRE(s.db.execute("INSERT INTO packages(id, kind) VALUES('core:nestopia:nightly', 'emu_core'), "
                         "('emu:retroarch:nightly', 'emulator')")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO system_defaults(system_id, choice_key, priority) "
                         "VALUES('nes', 'core:nestopia', 0)")
                .has_value());
    const std::string idx(32, 'x');
    auto ins_pv = s.db.prepare(
        "INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
        "VALUES('core:nestopia:nightly', ?1, 'current', 100), ('emu:retroarch:nightly', zeroblob(32), "
        "'current', 100)");
    REQUIRE(ins_pv.has_value());
    REQUIRE(ins_pv->bind_blob(1, std::as_bytes(std::span(idx))).has_value());
    REQUIRE(ins_pv->step().has_value());
    REQUIRE(s.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) "
                         "VALUES(10, 'emu', 'nes', 'Mario', 'mario', 1, 100)")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO game_ext_ids(game_id, source, ext_id) "
                         "VALUES(10, 'emu', 'nes:0123456789abcdef')")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) "
                         "VALUES(101, 10, 'nes', 'Mario (Europe)'), (102, 10, 'nes', 'Mario (USA)')")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO file_objects(id, vol_serial, file_id, size, mtime_ns, state) "
                         "VALUES(1, 1, x'00000000000000000000000000000000', 1, 1, 'changed')")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) "
                         "VALUES(101, 'Mario.nes', 1), (102, 'Mario (USA).nes', 1)")
                .has_value());

    const auto call_rt = [&](bhttp::verb verb, std::string target, std::string body = {},
                             std::string if_none_match = {}) {
        Request req{verb, target, 11};
        req.set(bhttp::field::host, "emustart.lan:8443");
        req.set(bhttp::field::authorization, "Bearer " + token);
        if (!body.empty()) {
            req.set(bhttp::field::content_type, "application/json");
        }
        if (!if_none_match.empty()) {
            req.set(bhttp::field::if_none_match, if_none_match);
        }
        req.body() = std::move(body);
        req.prepare_payload();
        return rt_disp.handle(req, Context{NetworkZone::private_, "192.168.1.5"});
    };

    // GET /api/v1/runtime/packages: RuntimeSet + ETag/304.
    const Response pkgs = call_rt(bhttp::verb::get, "/api/v1/runtime/packages");
    REQUIRE(pkgs.result() == bhttp::status::ok);
    REQUIRE(pkgs.find(bhttp::field::etag) != pkgs.end());
    const auto pkgs_json = boost::json::parse(pkgs.body()).as_object();
    REQUIRE(pkgs_json.at("items").as_array().size() == 2);
    CHECK(es::api::parse_runtime_set(pkgs.body()).value().items[0].package == "emu:retroarch:nightly");
    CHECK(pkgs_json.at("items").as_array()[1].as_object().at("package").as_string() ==
          "core:nestopia:nightly");
    CHECK(call_rt(bhttp::verb::get, "/api/v1/runtime/packages", {}, std::string(pkgs[bhttp::field::etag]))
              .result() == bhttp::status::not_modified);

    // GET /api/v1/games/{id}/runtime?variant=102.
    const Response rt_q =
        call_rt(bhttp::verb::get, "/api/v1/games/emu:nes:0123456789abcdef/runtime?variant=102");
    REQUIRE(rt_q.result() == bhttp::status::ok);
    CHECK(boost::json::parse(rt_q.body()).as_object().at("variant_id").as_int64() == 102);
    CHECK(boost::json::parse(rt_q.body()).as_object().at("game_id").as_string() ==
          "emu:nes:0123456789abcdef");
    CHECK(call_rt(bhttp::verb::get, "/api/v1/games/10/runtime").result_int() == 422);  // numer z bazy
    const auto full = es::api::parse_runtime_resolution(rt_q.body());
    INFO(rt_q.body());
    REQUIRE(full.has_value());
    CHECK(full->core == "core:nestopia:nightly");
    CHECK(full->launch_profile.entry == "Mario (USA).nes");
    CHECK(call_rt(bhttp::verb::get, "/api/v1/games/emu:nes:0123456789abcdef/runtime?variant=999")
              .result_int() == 422);

    // PUT wyboru emulatora: gra (200 z rozstrzygnięciem) i system (204).
    const std::string pick = R"({"choice":{"emulator":"retroarch","core":"nestopia","channel":"nightly"}})";
    const std::string game_pick = "/api/v1/me/games/emu:nes:0123456789abcdef/emulator";
    const Response picked = call_rt(bhttp::verb::put, game_pick, pick);
    REQUIRE(picked.result_int() == 200);
    CHECK(es::api::parse_runtime_resolution(picked.body())->choice_source ==
          es::api::RuntimeChoiceSource::game);
    CHECK(call_rt(bhttp::verb::put, game_pick, R"({"choice":null})").result_int() == 200);
    CHECK(call_rt(bhttp::verb::put, game_pick, "{}").result_int() == 422);
    CHECK(call_rt(bhttp::verb::put, game_pick, R"({"choice":{"emulator":"pcsx2","channel":"stable"}})")
              .result_int() == 422);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/systems/nes/emulator", pick).result_int() == 204);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/systems/snes/emulator", pick).result_int() == 404);

    // Rdzeń z listy, którego serwer jeszcze nie ma: wybór zapisany, pobranie zlecone raz.
    REQUIRE(s.db.execute("INSERT INTO cores(name, display, systems_json) VALUES('nowy', 'Nowy', '[\"nes\"]')")
                .has_value());
    REQUIRE(s.db.execute("INSERT INTO libretro_snapshot VALUES('nowy', 'x', '', '', 0, 1)").has_value());
    REQUIRE(s.db.execute("INSERT INTO system_defaults(system_id, choice_key, priority) "
                         "VALUES('nes', 'core:nowy', 9999)")
                .has_value());
    const std::string wanted = R"({"choice":{"emulator":"retroarch","core":"nowy","channel":"nightly"}})";
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/systems/nes/emulator", wanted).result_int() == 204);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/systems/nes/emulator", wanted).result_int() == 204);
    CHECK(s.db.query_text("SELECT count(*) FROM jobs WHERE target = 'want:nowy'").value() == "1");
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/systems/nes/emulator", pick).result_int() == 204);
    CHECK(s.db.query_text("SELECT count(*) FROM jobs WHERE target LIKE 'want:%'").value() == "1");

    // GET /api/v1/games/{id}: wersje i wybór konta.
    const auto details = [&] {
        const Response r = call_rt(bhttp::verb::get, "/api/v1/games/emu:nes:0123456789abcdef");
        REQUIRE(r.result() == bhttp::status::ok);
        return es::api::parse_game_details(r.body()).value();
    };
    REQUIRE(details().variants.size() == 2);
    CHECK(details().variants[0].package == "rom:101");
    CHECK(details().variants[0].is_default);
    CHECK_FALSE(details().variant_choice.has_value());

    // GET /api/v1/packages/rom:<id>/index: 404 bez plików, 202 z postępem, 409 po błędzie, gotowy → zwykła
    // trasa (tu brak wersji = 404).
    es::srv::emu::RomState state;
    std::int64_t asked = 0;
    rt_disp.set_rom_packages([&](std::int64_t variant) -> std::expected<es::srv::emu::RomState, std::string> {
        asked = variant;
        return state;
    });
    const auto rom_index = [&] { return call_rt(bhttp::verb::get, "/api/v1/packages/rom:101/index"); };
    CHECK(rom_index().result_int() == 404);
    CHECK(asked == 101);
    state = {es::srv::emu::RomReadiness::preparing, 5, 20, {}};
    const Response wait = rom_index();
    CHECK(wait.result_int() == 202);
    CHECK(wait[bhttp::field::retry_after] == "2");
    CHECK(boost::json::parse(wait.body()).as_object().at("done").to_number<int>() == 5);
    CHECK(boost::json::parse(wait.body()).as_object().at("total").to_number<int>() == 20);
    state = {es::srv::emu::RomReadiness::failed, 0, 0, "plik gra.nes: niedostępny"};
    CHECK(rom_index().result_int() == 409);
    state = {es::srv::emu::RomReadiness::ready, 0, 0, {}};
    CHECK(rom_index().result_int() == 404);
    // Pliki wprost (8-42): plik bez folderu na dysku, zły i nieznany numer wersji.
    const auto direct = [&](const std::string& rom) {
        return call_rt(bhttp::verb::get, "/api/v1/packages/rom:101/index?rom=" + rom).result_int();
    };
    CHECK(direct("files") == 404);
    CHECK(direct("abc") == 422);
    CHECK(direct(std::string(80, 'z')) == 422);
    CHECK(direct(std::string(15, '0') + "9" + std::string(64, 'a')) == 410);
    asked = 0;
    CHECK(call_rt(bhttp::verb::get, "/api/v1/packages/gog:101/index").result_int() == 404);
    CHECK(asked == 0);

    // PUT /api/v1/me/games/{id}/variant: 400, 422, 404, 200 (wybór) i 200 (null).
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/games/emu:nes:0123456789abcdef/variant", "{").result_int() ==
          400);
    CHECK(
        call_rt(bhttp::verb::put, "/api/v1/me/games/emu:nes:0123456789abcdef/variant", R"({"variant_id":-1})")
            .result_int() == 422);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/games/emu:nes:ffffffffffffffff/variant",
                  R"({"variant_id":null})")
              .result_int() == 404);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/games/emu:nes:0123456789abcdef/variant",
                  R"({"variant_id":102})")
              .result_int() == 200);
    CHECK(details().variant_choice == 102);
    CHECK(details().variants[0].is_default);  // domyślna według preferencji, nie wyboru
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/games/emu:nes:0123456789abcdef/variant",
                  R"({"variant_id":null})")
              .result_int() == 200);

    const auto fresh =
        es::api::parse_account_preferences(call_rt(bhttp::verb::get, "/api/v1/me/preferences").body())
            .value();
    CHECK(fresh == es::api::AccountPreferences{});  // nic nie zapisano: `saved` = false
    // GET/PUT /api/v1/me/preferences: 400, 422 (zły wzorzec i >16 elementów), 200 + puste tablice.
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/preferences", "{").result_int() == 400);
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/preferences", R"({"rom_languages":["bad lang!"]})")
              .result_int() == 422);
    std::string too_many = R"({"rom_regions":[)";
    for (int i = 0; i < 17; ++i) {
        too_many += (i ? ",\"R\"" : "\"R\"");
    }
    too_many += "]}";
    CHECK(call_rt(bhttp::verb::put, "/api/v1/me/preferences", too_many).result_int() == 422);

    const Response put_p = call_rt(
        bhttp::verb::put, "/api/v1/me/preferences",
        R"({"rom_regions":[],"rom_languages":["pl"],"prefer_translation":true,"show_hidden_variants":true})");
    REQUIRE(put_p.result() == bhttp::status::ok);
    const Response get_p = call_rt(bhttp::verb::get, "/api/v1/me/preferences");
    REQUIRE(get_p.result() == bhttp::status::ok);
    const auto pj = boost::json::parse(get_p.body()).as_object();
    CHECK(pj.at("rom_regions").as_array().empty());
    CHECK(pj.at("prefer_translation").as_bool());
    CHECK(pj.at("show_hidden_variants").as_bool());
    CHECK(pj.at("saved").as_bool());
}

TEST_CASE("6c-1: zapisy gier przez API - kawalki, wersje, konflikt, cudze konto", "[fast][http][saves]") {
    Server s;
    infra::SaveStore saves(s.db, s.media_dir.path / "saves");
    const auto [device, token] = s.login("alice");
    const auto [device2, other] = s.login("admin");
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/saves/snes_a", {}, token).result() ==
          bhttp::status::not_found);
    s.dispatcher.set_saves(&saves);

    const std::string text = "stan gry";
    const std::string sha = es::crypto::to_hex(es::crypto::sha256(text));
    es::api::SaveCommit commit{
        {"retroarch", "snes9x", 1, es::api::SaveKind::saves}, 0, {{"gra.srm", 8, 1, {sha}}}};
    const auto post = [&](const std::string& who) {
        return s.call(bhttp::verb::post, "/api/v1/me/saves/snes_a", es::api::to_json(commit), who);
    };
    const auto put = [&](const std::string& body, const char* type) {
        Request req{bhttp::verb::put, "/api/v1/me/save-chunks/" + sha, 11};
        req.set(bhttp::field::host, "emustart.lan:8443");
        req.set(bhttp::field::content_type, type);
        req.set(bhttp::field::authorization, "Bearer " + token);
        req.body() = body;
        req.prepare_payload();
        return s.dispatcher.handle(req, Context{NetworkZone::private_, "192.168.1.5"});
    };
    CHECK(es::api::parse_save_commit_result(post(token).body()).value().missing == std::vector{sha});
    CHECK(put(text, "application/json").result() == bhttp::status::unsupported_media_type);
    CHECK(put("inne bajty", "application/octet-stream").result() == bhttp::status::unprocessable_entity);
    CHECK(put(text, "application/octet-stream").result() == bhttp::status::no_content);
    const auto version = es::api::parse_save_commit_result(post(token).body()).value().version;
    REQUIRE(version > 0);

    const auto changes = [&](const std::string& query) {
        return es::api::parse_save_changes(
                   s.call(bhttp::verb::get, "/api/v1/me/saves" + query, {}, token).body())
            .value()
            .items;
    };
    REQUIRE(changes("").size() == 1);
    CHECK(changes("")[0] == es::api::SaveChange{"snes_a", commit.key, version});
    CHECK(changes("?since=" + std::to_string(version)).empty());
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/saves", {}, other).body() == R"({"items":[]})");
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/saves?since=x", {}, token).result() != bhttp::status::ok);
    const std::string files = "/api/v1/me/saves/snes_a/" + std::to_string(version);
    CHECK(es::api::parse_save_list(s.call(bhttp::verb::get, "/api/v1/me/saves/snes_a", {}, token).body())
              .value()
              .bundles.size() == 1);
    CHECK(es::api::parse_save_files(s.call(bhttp::verb::get, files, {}, token).body()).value().files ==
          commit.files);
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/save-chunks/" + sha, {}, token).body() == text);
    CHECK(s.call(bhttp::verb::get, files, {}, other).result() == bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/save-chunks/" + sha, {}, other).result() ==
          bhttp::status::not_found);
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/saves/A.B", {}, token).result() ==
          bhttp::status::unprocessable_entity);
    CHECK(s.call(bhttp::verb::get, "/api/v1/me/save-chunks/x", {}, token).result() ==
          bhttp::status::unprocessable_entity);

    const auto slot = s.call(bhttp::verb::put, "/api/v1/me/saves/snes_a/slot", R"({"slot":2,"at":1})", token);
    CHECK(es::api::parse_save_slot(slot.body()).value().slot == 2);
    CHECK(s.call(bhttp::verb::put, "/api/v1/me/saves/snes_a/slot", R"({"slot":9,"at":1})", token).result() ==
          bhttp::status::unprocessable_entity);

    commit.files[0].name = "gra.rtc";  // drugie urządzenie zaczynało od pustego
    CHECK(post(token).result() == bhttp::status::conflict);
}

TEST_CASE("8-64: paczka kluczy gracza - wlasna, z kolejnymi wersjami, usuwana haslem",
          "[fast][http][vault]") {
    Server s;
    const auto alice = s.login("alice").second;
    const auto admin = s.login("admin").second;
    const std::string path = "/api/v1/me/secret-vault";
    const auto get = [&](const std::string& who) { return s.call(bhttp::verb::get, path, {}, who); };
    const auto put = [&](const es::api::SecretVault& v, const std::string& who) {
        return s.call(bhttp::verb::put, path, es::api::to_json(v), who).result();
    };
    const auto vault = [](char id, std::int64_t revision, char data) {
        es::api::SecretVault v;
        v.vault_id = std::string(32, id);
        v.revision = revision;
        v.salt = std::string(22, 'A');
        v.wrapped_dek = {std::string(16, 'A'), std::string(43, 'A'), std::string(22, 'A')};
        v.payload = {std::string(16, 'A'), std::string(64, data), std::string(22, 'A')};
        return v;
    };
    CHECK(get({}).result() == bhttp::status::unauthorized);
    CHECK(s.call(bhttp::verb::put, path, es::api::to_json(vault('a', 1, 'x'))).result() ==
          bhttp::status::unauthorized);
    CHECK(get(alice).result() == bhttp::status::not_found);
    CHECK(put(vault('a', 2, 'x'), alice) == bhttp::status::conflict);
    CHECK(put(vault('a', 1, 'x'), alice) == bhttp::status::no_content);
    CHECK(put(vault('a', 1, 'x'), alice) == bhttp::status::no_content);  // ponowienie po utraconej odpowiedzi
    CHECK(put(vault('a', 1, 'y'), alice) == bhttp::status::conflict);
    CHECK(put(vault('b', 1, 'y'), alice) == bhttp::status::conflict);
    CHECK(put(vault('a', 2, 'y'), alice) == bhttp::status::no_content);
    CHECK(put(vault('a', 2, 'z'), alice) == bhttp::status::conflict);  // drugi komputer z tej samej wersji
    CHECK(put(vault('b', 3, 'z'), alice) == bhttp::status::conflict);
    const auto got = get(alice);
    CHECK(es::api::parse_secret_vault(got.body()).value() == vault('a', 2, 'y'));
    CHECK(got[bhttp::field::cache_control] == "no-store");
    CHECK(get(admin).result() == bhttp::status::not_found);  // konto administratora też widzi tylko swoją

    const auto reset = [&](const std::string& password, char id) {
        return s
            .call(bhttp::verb::post, path + "/reset",
                  es::api::to_json(es::api::SecretVaultReset{password, std::string(32, id)}), alice)
            .result();
    };
    CHECK(reset("zupelnie-inne-haslo", 'a') == bhttp::status::forbidden);
    CHECK(reset(kHasloTestowe, 'b') == bhttp::status::conflict);
    CHECK(get(alice).result() == bhttp::status::ok);
    CHECK(reset(kHasloTestowe, 'a') == bhttp::status::no_content);
    CHECK(get(alice).result() == bhttp::status::not_found);
    CHECK(put(vault('a', 1, 'x'), alice) == bhttp::status::conflict);  // spóźnione zapisy usuniętej paczki
    CHECK(put(vault('a', 3, 'z'), alice) == bhttp::status::conflict);
    CHECK(put(vault('b', 1, 'n'), alice) == bhttp::status::no_content);
    CHECK(es::api::parse_secret_vault(get(alice).body()).value() == vault('b', 1, 'n'));

    REQUIRE(s.db.execute("DELETE FROM users WHERE login = 'alice'").has_value());
    CHECK(s.db.query_text("SELECT CAST(count(*) AS TEXT) FROM user_secret_vaults").value() == "0");
}
