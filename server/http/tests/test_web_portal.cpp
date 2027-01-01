// Strona serwera (6b-16): kolejność Google → konto → link, zaproszenia, CSRF, sesje. Google udaje
// `transport`.
#include "es/crypto/base64.hpp"
#include "es/crypto/hash.hpp"
#include "es/srv/http/web_portal.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <filesystem>
#include <fstream>

using namespace es::srv;
using namespace es::srv::http;
namespace json = boost::json;

namespace {

const std::string kHaslo = "bardzo-dlugie-haslo";  // skipcq: SCT-A000
const std::string kHost = "gry.example.org";

class FakeHasher final : public app::PasswordHasher {
public:
    std::string hash(std::string_view p) override { return "h:" + std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        return stored == "h:" + std::string(p);
    }
};

std::string between(const std::string& s, const std::string& a, const std::string& b) {
    const auto i = s.find(a);
    if (i == std::string::npos) {
        return {};
    }
    return s.substr(i + a.size(), s.find(b, i + a.size()) - i - a.size());
}

std::string token_of(const json::object& claims) {
    const std::string body = json::serialize(claims);
    return "eyJ9." +
           es::crypto::base64url_encode(
               std::span(reinterpret_cast<const std::uint8_t*>(body.data()), body.size())) +  // NOLINT
           ".podpis";
}

struct Browser {
    std::map<std::string, std::string> cookies;
};

struct Fixture {
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("es-portal-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    infra::Database db;
    infra::AccountStore store;
    FakeHasher hasher;
    app::UnixMs clock = 1'700'000'000'000;
    app::AuthService auth;
    infra::SecretStore secrets;
    json::object claims;     // pola tokenu; `nonce` dopisywany z adresu logowania
    std::string token_body;  // ostatnie żądanie wymiany kodu
    std::string location;    // ostatni adres logowania Google
    WebPortal portal;
    Context ctx{es::api::NetworkZone::public_, "203.0.113.7"};

    static infra::Database migrated() {
        auto d = infra::Database::open_memory();
        REQUIRE(d.has_value());
        REQUIRE(infra::migrate(*d, infra::server_migrations()).has_value());
        return std::move(*d);
    }
    static infra::SecretStore open_secrets(const std::filesystem::path& dir) {
        std::filesystem::create_directories(dir);
        return infra::SecretStore::open(dir / "secrets.bin").value();
    }

    Fixture()
        : db(migrated()),
          store(db),
          auth(store, hasher, app::AuthConfig{std::string(32, 'a')}, [this] { return clock; }),
          secrets(open_secrets(dir)),
          portal(
              auth, store, secrets,
              [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
                  token_body = r.body;
                  json::object c = claims;
                  if (!c.contains("nonce")) {
                      c["nonce"] = between(location, "&nonce=", "&");
                  }
                  es::net::Response res{bhttp::status::ok, 11};
                  res.body() = json::serialize(json::object{{"id_token", token_of(c)}});
                  return res;
              },
              [this] { return clock; }) {
        REQUIRE(secrets.set("google_client_id", infra::SecretValue("klient")).has_value());
        REQUIRE(secrets.set("google_client_secret", infra::SecretValue("tajne")).has_value());
        portal.configure(
            {kHost, [](std::string_view code) { return "esn-enroll:?code=" + std::string(code); }, {}});
        as("sub-1", "Jan@Example.com");
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;
    ~Fixture() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    void as(const std::string& sub, const std::string& email) {
        claims = {{"iss", "https://accounts.google.com"},
                  {"aud", "klient"},
                  {"exp", clock / 1000 + 3600},
                  {"email_verified", true},
                  {"sub", sub},
                  {"email", email}};
    }

    Response call(Browser& b, Request r) {
        r.set(bhttp::field::host, kHost);
        std::string all;
        for (const auto& [k, v] : b.cookies) {
            all += (all.empty() ? "" : "; ") + k + "=" + v;
        }
        r.set(bhttp::field::cookie, all);
        REQUIRE(portal.handles(r, ctx));
        Response res = portal.handle(r, ctx);
        for (const auto& f : res) {
            if (f.name() == bhttp::field::set_cookie) {
                const std::string one(f.value());
                CHECK(one.starts_with("__Host-"));
                CHECK(one.ends_with("; Path=/; HttpOnly; Secure; SameSite=Lax"));
                const auto eq = one.find('=');
                b.cookies[one.substr(0, eq)] = one.substr(eq + 1, one.find(';') - eq - 1);
            }
        }
        return res;
    }
    Response get(Browser& b, const std::string& path) { return call(b, Request{bhttp::verb::get, path, 11}); }
    static Request post_request(const std::string& path, const json::object& body) {
        Request r{bhttp::verb::post, path, 11};
        r.set(bhttp::field::content_type, "application/json");
        r.set(bhttp::field::origin, "https://" + kHost);
        r.set("X-EmuStart-Web", "1");
        r.body() = json::serialize(body);
        return r;
    }
    json::object post(Browser& b, const std::string& path, const json::object& body = {}) {
        return json::parse(call(b, post_request(path, body)).body()).as_object();
    }
    json::object me(Browser& b) { return json::parse(get(b, "/web/me").body()).as_object(); }

    // Pełne logowanie Google; zwraca adres powrotu (`/` albo `/?blad=…`).
    std::string login(Browser& b, const std::string& query = "") {
        location = std::string(get(b, "/auth/google" + query)[bhttp::field::location]);
        if (!location.starts_with("https://accounts.google.com/")) {
            return location;
        }
        const Response res =
            get(b, "/auth/google/callback?code=k%2F1&state=" + between(location, "&state=", "&"));
        return std::string(res[bhttp::field::location]);
    }
    std::string login_invite(Browser& b, const std::string& invite_url) {
        return login(b, invite_url.substr(invite_url.find('?')));
    }
};

}  // namespace

TEST_CASE("Strona: zaproszony zaklada konto i dopiero wtedy dostaje link dla urzadzenia", "[fast][portal]") {
    Fixture f;
    Browser b;
    CHECK(f.me(b)["state"] == "out");
    CHECK(f.login(b) == "/?blad=brak-zaproszenia");

    const std::string link = f.portal.invite({"jan@example.com", std::nullopt}, "test").value().url;
    CHECK(link.starts_with("https://gry.example.org/?zaproszenie="));
    // Bez linku z zaproszenia albo z obcym originem nie ma wejścia mimo istniejącego zaproszenia.
    CHECK(f.login(b) == "/?blad=brak-zaproszenia");
    {
        Request bad_origin{bhttp::verb::get, "/auth/google" + link.substr(link.find('?')), 11};
        bad_origin.set(bhttp::field::origin, "https://evil.example");
        CHECK(f.call(b, bad_origin)[bhttp::field::location] == "/?blad=sesja");
    }
    CHECK(f.login_invite(b, link) == "/");
    // PKCE: skrót weryfikatora z wymiany równa się wyzwaniu z adresu; kod wraca bez zmian.
    const std::string verifier = f.token_body.substr(f.token_body.find("code_verifier=") + 14);
    CHECK(between(f.location + "&", "code_challenge=", "&") ==
          es::crypto::base64url_encode(es::crypto::sha256(verifier)));
    CHECK(f.token_body.find("code=k%2F1&") != std::string::npos);

    CHECK(f.me(b)["state"] == "new");
    CHECK_FALSE(f.post(b, "/web/code")["ok"].as_bool());  // bez konta nie ma linku
    CHECK(f.store.active_enroll_codes(f.clock).value().empty());
    CHECK_FALSE(f.post(b, "/web/account", {{"login", "jan"}, {"password", "krotkie"}})["ok"].as_bool());
    CHECK(f.post(b, "/web/account", {{"login", "jan"}, {"password", kHaslo}})["ok"].as_bool());
    CHECK(f.me(b)["account"] == "jan");
    CHECK(f.portal.store().invites().value().empty());

    const json::object first = f.post(b, "/web/code");
    CHECK(std::string_view(first.at("svg").as_string()).starts_with("<svg"));
    const std::string old = json::value_to<std::string>(first.at("uri")).substr(17);
    const std::string code = json::value_to<std::string>(f.post(b, "/web/code").at("uri")).substr(17);
    const app::Peer out{es::api::NetworkZone::public_, "198.51.100.1"};
    CHECK(f.auth.enroll({"", "", "PC", old}, out).error() == es::api::ErrorCode::unauthorized);
    CHECK(f.auth.enroll({"", "", "PC", code}, out)->device_token.has_value());

    // Następne logowanie nie potrzebuje zaproszenia.
    Browser again;
    CHECK(f.login(again) == "/");
    CHECK(f.me(again)["state"] == "in");
    CHECK(f.post(again, "/web/logout")["ok"].as_bool());
    CHECK(f.me(again)["state"] == "out");
}

TEST_CASE("Strona: zaproszenie do istniejacego konta, inny adres, termin i zajeta nazwa", "[fast][portal]") {
    Fixture f;
    Browser b;
    const auto ola = f.auth.create_user("ola", kHaslo, es::api::UserRole::user).value();
    const std::string link = f.portal.invite({"OLA@example.com", "ola"}, "test").value().url;
    CHECK(f.login(b, link.substr(link.find('?'))) == "/?blad=inny-adres");
    f.as("sub-ola", "ola@example.com");
    CHECK(f.login_invite(b, link) == "/");
    CHECK(f.me(b)["account"] == "ola");
    const auto panel = f.portal.admin_state().value();
    CHECK(panel.google_ready);
    CHECK(panel.redirect_uri == "https://gry.example.org/auth/google/callback");
    CHECK(panel.invites.empty());
    CHECK(panel.links == std::vector<es::api::WebLinkInfo>{{ola, "ola", "ola@example.com"}});
    CHECK(es::api::parse_web_admin_state(es::api::to_json(panel)).value() == panel);
    CHECK(f.portal.invite({"x@example.com", "nie-ma"}, "test").error() == es::api::ErrorCode::not_found);

    // Nawet gdy Jan ma własne zaproszenie, kliknięcie cudzego linku zostaje odrzucone.
    f.as("sub-1", "jan@example.com");
    const std::string jan_link = f.portal.invite({"jan@example.com", std::nullopt}, "test").value().url;
    const std::string other_link = f.portal.invite({"other@example.com", std::nullopt}, "test").value().url;
    CHECK(f.login_invite(b, other_link) == "/?blad=inny-adres");
    (void)jan_link;

    f.as("sub-2", "nowy@example.com");
    const std::string nowy_link = f.portal.invite({"nowy@example.com", std::nullopt}, "test").value().url;
    Browser n;
    CHECK(f.login_invite(n, nowy_link) == "/");
    CHECK_FALSE(f.post(n, "/web/account", {{"login", "ola"}, {"password", kHaslo}})["ok"].as_bool());
    f.clock += 31LL * 24 * 60 * 60 * 1000;
    f.as("sub-2", "nowy@example.com");
    CHECK(f.login(n) == "/?blad=brak-zaproszenia");
    CHECK_FALSE(f.portal.invite({"bez-malpy", std::nullopt}, "test").has_value());
}

TEST_CASE("Strona: zly token Google, obca przegladarka i powtorzony powrot nie loguja", "[fast][portal]") {
    Fixture f;
    const std::string link = f.portal.invite({"jan@example.com", std::nullopt}, "test").value().url;
    const std::string q = link.substr(link.find('?'));
    const json::object good = f.claims;
    const auto refused = [&](const char* key, json::value v) {
        f.claims = good;
        f.claims[key] = std::move(v);
        Browser b;
        return f.login(b, q) == "/?blad=google" && f.me(b)["state"] == "out";
    };
    CHECK(refused("iss", "https://evil.example"));
    CHECK(refused("aud", "inny"));
    CHECK(refused("exp", f.clock / 1000));
    CHECK(refused("nonce", "obcy"));
    CHECK(refused("email_verified", false));
    CHECK(refused("sub", ""));
    f.claims = good;

    Browser victim;
    Browser thief;
    f.location = std::string(f.get(thief, "/auth/google" + q)[bhttp::field::location]);
    const std::string back = "/auth/google/callback?code=x&state=" + between(f.location, "&state=", "&");
    CHECK(f.get(victim, back)[bhttp::field::location] == "/?blad=sesja");  // brak ciasteczka logowania
    CHECK(f.get(thief, back)[bhttp::field::location] == "/");
    CHECK(f.get(thief, back)[bhttp::field::location] == "/?blad=sesja");  // `state` jednorazowy
}

TEST_CASE("Strona: klient Windows do pobrania tylko dla zalogowanego", "[fast][portal]") {
    Fixture f;
    std::ofstream(f.dir / "EmuStart-0.1.5-windows.zip", std::ios::binary) << "PK-dane";
    std::ofstream(f.dir / "windows.json", std::ios::binary)
        << R"({"release":"{\"api\":1,\"product\":\"es-client\",\"platform\":\"windows\",\"version\":\"0.1.5\",)"
        << R"(\"file\":\"EmuStart-0.1.5-windows.zip\",\"size\":7,\"sha256\":\")" << std::string(64, 'a')
        << R"(\"}","signature":""})";
    std::ofstream(f.dir / "EmuStart-0.1.5-android.apk", std::ios::binary) << "APK-dane";
    std::ofstream(f.dir / "android.json", std::ios::binary)
        << R"({"release":"{\"api\":1,\"product\":\"es-client\",\"platform\":\"android\",\"version\":\"0.1.5\",)"
        << R"(\"file\":\"EmuStart-0.1.5-android.apk\",\"size\":8,\"sha256\":\")" << std::string(64, 'b')
        << R"(\"}","signature":""})";
    f.portal.configure({kHost, [](std::string_view) { return std::string("esn-enroll:?"); }, f.dir});
    Browser b;
    (void)f.auth.create_user("ola", kHaslo, es::api::UserRole::user).value();
    const std::string link = f.portal.invite({"jan@example.com", "ola"}, "test").value().url;
    REQUIRE(f.login_invite(b, link) == "/");
    CHECK(f.me(b)["program"].to_number<int>() == 7);
    CHECK(f.me(b)["android"].to_number<int>() == 8);
    Request r{bhttp::verb::get, "/dl/emustart-windows", 11};
    r.set(bhttp::field::host, kHost);
    r.set(bhttp::field::cookie, "__Host-es_portal=" + b.cookies["__Host-es_portal"]);
    std::optional<FileSlice> slice;
    CHECK(f.portal.handle(r, f.ctx, &slice).result() == bhttp::status::ok);
    REQUIRE(slice.has_value());
    std::string body(static_cast<std::size_t>(slice->length), ' ');
    slice->file.in->read(body.data(), static_cast<std::streamsize>(body.size()));
    CHECK(body == "PK-dane");

    Request ra{bhttp::verb::get, "/dl/emustart-android", 11};
    ra.set(bhttp::field::host, kHost);
    ra.set(bhttp::field::cookie, "__Host-es_portal=" + b.cookies["__Host-es_portal"]);
    std::optional<FileSlice> apk_slice;
    CHECK(f.portal.handle(ra, f.ctx, &apk_slice).result() == bhttp::status::ok);
    REQUIRE(apk_slice.has_value());
    std::string apk_body(static_cast<std::size_t>(apk_slice->length), ' ');
    apk_slice->file.in->read(apk_body.data(), static_cast<std::streamsize>(apk_body.size()));
    CHECK(apk_body == "APK-dane");
}

TEST_CASE("Strona: link przestaje dzialac po wylogowaniu i odlaczeniu Google", "[fast][portal]") {
    Fixture f;
    const auto id = f.auth.create_user("ola", kHaslo, es::api::UserRole::user).value();
    const std::string link = f.portal.invite({"jan@example.com", "ola"}, "test").value().url;
    const auto code_of = [&](Browser& b) {
        const std::string uri(f.post(b, "/web/code")["uri"].as_string());
        return uri.substr(uri.find("code=") + 5);
    };
    const auto works = [&](const std::string& code) {
        const auto found = f.store.find_enroll_code(es::crypto::sha256(code));
        REQUIRE(found.has_value());
        return found->has_value();
    };
    Browser first;
    REQUIRE(f.login_invite(first, link) == "/");
    const std::string a = code_of(first);
    CHECK(works(a));
    (void)f.post(first, "/web/logout");
    CHECK_FALSE(works(a));

    Browser second;
    REQUIRE(f.login(second) == "/");
    const std::string c = code_of(second);
    REQUIRE(f.portal.unlink(id, "test").has_value());
    CHECK_FALSE(works(c));
}

TEST_CASE("Strona: zmienione zaproszenie nie zaklada nowego konta, najwyzej 5 sesji na goscia",
          "[fast][portal]") {
    Fixture f;
    (void)f.auth.create_user("ola", kHaslo, es::api::UserRole::user).value();
    const std::string link = f.portal.invite({"jan@example.com", std::nullopt}, "test").value().url;
    Browser b;
    REQUIRE(f.login_invite(b, link) == "/");
    const std::string link2 = f.portal.invite({"jan@example.com", "ola"}, "test").value().url;
    (void)f.post(b, "/web/account", {{"login", "jan"}, {"password", kHaslo}});
    CHECK_FALSE(f.store.find_user_by_login("jan").value().has_value());

    std::vector<Browser> many(6);
    for (std::size_t i = 0; i < many.size(); ++i) {
        REQUIRE((i == 0 ? f.login_invite(many[i], link2) : f.login(many[i])) == "/");
        f.clock += 1000;
    }
    CHECK(f.me(many.front())["state"] == "out");
    CHECK(f.me(many.at(1))["state"] == "in");
    CHECK(f.me(many.back())["state"] == "in");
}

TEST_CASE("Strona: CSRF, koniec sesji i zmiana hasla tylko swiezo po logowaniu", "[fast][portal]") {
    Fixture f;
    Browser b;
    const auto ola = f.auth.create_user("ola", kHaslo, es::api::UserRole::user).value();
    const std::string link = f.portal.invite({"jan@example.com", "ola"}, "test").value().url;
    REQUIRE(f.login_invite(b, link) == "/");
    Request r = Fixture::post_request("/web/code", {});
    r.set(bhttp::field::origin, "https://evil.example");
    CHECK(f.call(b, r).result() == bhttp::status::forbidden);
    r = Fixture::post_request("/web/code", {});
    r.erase("X-EmuStart-Web");
    CHECK(f.call(b, r).result() == bhttp::status::forbidden);

    CHECK(f.post(b, "/web/password", {{"password", "nowe-dlugie-haslo"}})["ok"].as_bool());
    CHECK(f.store.find_user_by_login("ola").value()->second == "h:nowe-dlugie-haslo");
    f.clock += 11LL * 60 * 1000;
    CHECK_FALSE(f.post(b, "/web/password", {{"password", kHaslo}})["ok"].as_bool());
    CHECK(f.me(b)["state"] == "in");

    SECTION("konto odlaczone od Google") {
        REQUIRE(f.portal.store().unlink(ola).value());
    }
    SECTION("konto wylaczone") {
        REQUIRE(f.auth.set_disabled(ola, true).has_value());
    }
    SECTION("12 godzin") {
        f.clock += 12LL * 60 * 60 * 1000;
    }
    CHECK(f.me(b)["state"] == "out");
    CHECK(f.post(b, "/web/code")["login"].as_bool());
}

TEST_CASE("Strona: tylko pod nazwa tunelu w strefie publicznej; naglowki, pliki i limity", "[fast][portal]") {
    Fixture f;
    Request r{bhttp::verb::get, "/", 11};
    r.set(bhttp::field::host, "inny.example.org");
    CHECK_FALSE(f.portal.handles(r, f.ctx));
    r.set(bhttp::field::host, "GRY.example.org:443");
    CHECK(f.portal.handles(r, f.ctx));
    CHECK_FALSE(f.portal.handles(r, Context{es::api::NetworkZone::private_, "10.0.0.2"}));
    r.target("/api/v1/server/info");
    CHECK_FALSE(f.portal.handles(r, f.ctx));

    Browser b;
    const Response page = f.get(b, "/");
    CHECK(page.body().starts_with("<!doctype html>"));
    CHECK(std::string_view(page["Content-Security-Policy"]).find("frame-ancestors 'none'") !=
          std::string_view::npos);
    CHECK(f.get(b, "/portal/portal.js")[bhttp::field::content_type] == "text/javascript; charset=utf-8");
    CHECK(f.get(b, "/portal/../secrets.bin").result() == bhttp::status::not_found);
    CHECK(f.get(b, "/dl/emustart-windows")[bhttp::field::location] == "/");

    // Obca strona może wywołać adres powrotu w cudzej przeglądarce: nie blokuje to adresu gościa.
    for (int i = 0; i < 40; ++i) {
        CHECK(f.get(b, "/auth/google/callback?code=x&state=zly")[bhttp::field::location] == "/?blad=sesja");
    }
    CHECK_FALSE(f.auth.is_blocked({f.ctx.zone, f.ctx.peer_addr}).value());
    REQUIRE(f.secrets.erase("google_client_id").has_value());
    CHECK(f.get(b, "/auth/google")[bhttp::field::location] == "/?blad=konfiguracja");
}
