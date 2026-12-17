// Logowanie serwera do GOG (5a-2): login_id (T-46), wymiana kodu i odświeżenie tylko POST-em (R5-01), tokeny
// w sejfie, stan konta, zdarzenie `gog.auth_required`. Atrapa GOG to funkcja transportu, która zapisuje
// każde żądanie; klient HTTPS ma własne testy (es_net).
#include "es/srv/app/db_lock.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace es::srv::gog;
using namespace es::srv::infra;
using es::api::ErrorCode;
using es::api::GogAccountState;
namespace bhttp = boost::beast::http;

namespace {

// Wartości testowe atrapy, nie prawdziwe dane logowania.
const std::string kCode = "kod-logowania-123";
const std::string kAccess1 = "dostep-pierwszy";
const std::string kRefresh1 = "odswiezenie-pierwsze";  // skipcq: SCT-A000
const std::string kAccess2 = "dostep-drugi";
const std::string kRefresh2 = "odswiezenie-drugie";  // skipcq: SCT-A000
const std::string kActor = "local:S-1-5-21-1";

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_gog_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

es::net::Response json_reply(unsigned status, std::string body) {
    es::net::Response r{static_cast<bhttp::status>(status), 11};
    r.set(bhttp::field::content_type, "application/json");
    r.body() = std::move(body);
    r.prepare_payload();
    return r;
}

std::string tokens(const std::string& access, const std::string& refresh) {
    return R"({"access_token":")" + access + R"(","expires_in":3600,"token_type":"bearer","scope":"",)" +
           R"("session_id":"1","refresh_token":")" + refresh + R"(","user_id":"48628349957132247"})";
}

// Atrapa auth.gog.com: R5-01 — odrzuca żądanie z kodem, sekretem albo tokenem w adresie.
struct FakeGog {
    std::mutex mu;
    std::vector<es::net::PublicRequest> requests;
    std::function<es::net::NetResult<es::net::Response>(const es::net::PublicRequest&)> reply =
        [](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        if (r.body.find("grant_type=authorization_code") != std::string::npos) {
            return json_reply(200, tokens(kAccess1, kRefresh1));
        }
        return json_reply(200, tokens(kAccess2, kRefresh2));
    };

    es::net::NetResult<es::net::Response> operator()(const es::net::PublicRequest& r) {
        {
            const std::lock_guard lock(mu);
            requests.push_back(r);
        }
        const std::size_t q = r.url.find('?');
        if (q != std::string::npos) {
            for (const char* banned : {"code", "secret", "token", "refresh"}) {
                if (r.url.find(banned, q) != std::string::npos) {
                    return json_reply(418, "{}");
                }
            }
        }
        if (r.method != bhttp::verb::post || r.url != "https://auth.gog.com/token" ||
            r.content_type != "application/x-www-form-urlencoded") {
            return json_reply(404, "{}");
        }
        return reply(r);
    }
    std::size_t count() {
        const std::lock_guard lock(mu);
        return requests.size();
    }
};

struct Fixture {
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    std::int64_t clock = 1'000'000;
    FakeGog gog;
    std::unique_ptr<GogAuth> auth = make();

    std::unique_ptr<GogAuth> make() {
        return std::make_unique<GogAuth>(
            db, secrets, [this](const auto& r) { return gog(r); }, [this] { return clock; });
    }
    std::string start() {
        const auto s = auth->start();
        REQUIRE(s.has_value());
        return s->login_id;
    }
    void login() {
        const std::string id = start();
        REQUIRE(auth->finish({id, "https://embed.gog.com/on_login_success?origin=client&code=" + kCode, {}},
                             kActor)
                    .has_value());
    }
    std::string audit_text() {
        auto s = db.prepare(
            "SELECT coalesce(actor,'') || '|' || coalesce(action,'') || '|' || coalesce(detail,'') "
            "FROM audit_log ORDER BY id");
        REQUIRE(s.has_value());
        std::string out;
        while (s->step().value()) {
            out += s->column_text(0) + "\n";
        }
        return out;
    }
};

}  // namespace

TEST_CASE("GogAuth: start - login_id, auth_url z identyfikatorem Galaxy, bez sekretu", "[fast][gog]") {
    Fixture f;
    const auto s = f.auth->start();
    REQUIRE(s.has_value());
    CHECK(s->login_id.size() == 22);
    CHECK(s->expires_at == f.clock + GogAuth::kLoginTtlMs);
    CHECK(s->auth_url.starts_with("https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri="));
    CHECK(s->auth_url.find("client_secret") == std::string::npos);
    CHECK(es::api::parse_gog_login_start(es::api::to_json(*s)).has_value());  // zgodne z kontraktem
    CHECK(f.gog.count() == 0);
}

TEST_CASE("GogAuth R5-01: logowanie - kod i sekret tylko w tresci POST, tokeny w sejfie, nie w audycie",
          "[fast][gog]") {
    Fixture f;
    f.login();
    REQUIRE(f.gog.count() == 1);
    const auto& req = f.gog.requests.front();
    CHECK(req.url == "https://auth.gog.com/token");
    CHECK(req.body.find("grant_type=authorization_code") != std::string::npos);
    CHECK(req.body.find("code=" + kCode) != std::string::npos);
    CHECK(req.body.find("&client_secret=") != std::string::npos);

    const auto st = f.auth->status();
    REQUIRE(st.has_value());
    CHECK(st->state == GogAccountState::connected);
    CHECK(st->gog_user_id == "48628349957132247");
    CHECK_FALSE(st->last_error.has_value());
    const std::string status_json = es::api::to_json(*st);
    CHECK(es::api::parse_gog_status(status_json).has_value());
    CHECK(f.secrets.contains(GogAuth::kTokensSecret));
    CHECK(f.auth->access_token().value().reveal() == kAccess1);

    const std::string audit = f.audit_text();
    CHECK(audit.find("gog.connect") != std::string::npos);
    for (const std::string& canary : {kCode, kAccess1, kRefresh1}) {
        CHECK(audit.find(canary) == std::string::npos);
        CHECK(status_json.find(canary) == std::string::npos);
    }
    // Baza nie przechowuje tokenów, tylko nazwę wpisu sejfu.
    auto s = f.db.prepare("SELECT token_secret_ref FROM gog_account WHERE id = 1");
    REQUIRE(s.has_value());
    REQUIRE(s->step().value());
    CHECK(s->column_text(0) == "gog.tokens");
}

TEST_CASE("GogAuth T-46: zly, wygasly, zastapiony i zuzyty login_id - 404 bez zadania do GOG",
          "[fast][gog]") {
    Fixture f;
    const std::string first = f.start();
    const std::string second = f.start();  // unieważnia pierwszy
    CHECK(f.auth->finish({first, {}, kCode}, kActor).error() == ErrorCode::not_found);
    CHECK(f.auth->finish({std::string(22, 'A'), {}, kCode}, kActor).error() == ErrorCode::not_found);
    f.clock += GogAuth::kLoginTtlMs;
    CHECK(f.auth->finish({second, {}, kCode}, kActor).error() == ErrorCode::not_found);
    CHECK(f.gog.count() == 0);

    const std::string third = f.start();
    REQUIRE(f.auth->finish({third, {}, kCode}, kActor).has_value());
    CHECK(f.auth->finish({third, {}, kCode}, kActor).error() == ErrorCode::not_found);  // jednorazowy
    CHECK(f.gog.count() == 1);
}

TEST_CASE("GogAuth: adres koncowy bez kodu, z dwoma kodami, zly host w DTO", "[fast][gog]") {
    Fixture f;
    const std::string id = f.start();
    CHECK(f.auth->finish({id, "https://embed.gog.com/on_login_success?origin=client", {}}, kActor).error() ==
          ErrorCode::validation_failed);
    CHECK(f.auth->finish({id, "https://embed.gog.com/on_login_success?code=a&code=b", {}}, kActor).error() ==
          ErrorCode::validation_failed);
    CHECK(f.gog.count() == 0);
    CHECK_FALSE(
        es::api::parse_gog_login_finish(
            R"({"login_id":"AAAAAAAAAAAAAAAAAAAAAA","redirect_url":"https://evil.example/on_login_success?code=x"})")
            .has_value());
    CHECK_FALSE(es::api::parse_gog_login_finish(R"({"login_id":"AAAAAAAAAAAAAAAAAAAAAA"})").has_value());
    CHECK_FALSE(
        es::api::parse_gog_login_finish(
            R"({"login_id":"AAAAAAAAAAAAAAAAAAAAAA","code":"x","redirect_url":"https://embed.gog.com/on_login_success?code=x"})")
            .has_value());
    CHECK(es::api::parse_gog_login_finish(R"({"login_id":"AAAAAAAAAAAAAAAAAAAAAA","code":"x"})").has_value());
}

TEST_CASE("GogAuth: GOG odrzuca kod - 422; GOG niedostepny - 502 i login_id zostaje", "[fast][gog]") {
    Fixture f;
    std::string id = f.start();
    f.gog.reply = [](const auto&) -> es::net::NetResult<es::net::Response> {
        return std::unexpected(es::net::NetError{es::net::NetErrc::unreachable, "brak"});
    };
    CHECK(f.auth->finish({id, {}, kCode}, kActor).error() == ErrorCode::upstream_unavailable);
    f.gog.reply = [](const auto&) -> es::net::NetResult<es::net::Response> {
        return json_reply(400, R"({"error":"invalid_grant"})");
    };
    CHECK(f.auth->finish({id, {}, kCode}, kActor).error() ==
          ErrorCode::validation_failed);  // ten sam login_id
    CHECK(f.auth->status().value().last_error.has_value());
    CHECK(f.auth->status().value().state == GogAccountState::disconnected);
    CHECK(f.auth->finish({id, {}, kCode}, kActor).error() == ErrorCode::not_found);  // zużyty przy odmowie
    f.gog.reply = [](const auto&) -> es::net::NetResult<es::net::Response> {
        return json_reply(200, R"({"access_token":"x"})");  // niepełna odpowiedź
    };
    id = f.start();
    CHECK(f.auth->finish({id, {}, kCode}, kActor).error() == ErrorCode::upstream_unavailable);
    CHECK_FALSE(f.secrets.contains(GogAuth::kTokensSecret));
}

TEST_CASE("GogAuth R5-01: odswiezenie przed wygasnieciem POST-em, zapis w sejfie, po restarcie z sejfu",
          "[fast][gog]") {
    Fixture f;
    f.login();
    f.clock += 3600 * 1000 - GogAuth::kRefreshMarginMs - 1;  // jeszcze bez odświeżenia
    CHECK(f.auth->access_token().value().reveal() == kAccess1);
    CHECK(f.gog.count() == 1);
    f.clock += 2;
    CHECK(f.auth->access_token().value().reveal() == kAccess2);
    REQUIRE(f.gog.count() == 2);
    const auto& req = f.gog.requests.back();
    CHECK(req.body.find("grant_type=refresh_token") != std::string::npos);
    CHECK(req.body.find("refresh_token=" + kRefresh1) != std::string::npos);

    f.auth = f.make();  // restart: tokeny z sejfu
    CHECK(f.auth->access_token().value().reveal() == kAccess2);
    CHECK(f.gog.count() == 2);
}

TEST_CASE("GogAuth: rownoczesne wolania przy wygasajacym tokenie - jedno odswiezenie", "[fast][gog]") {
    Fixture f;
    f.login();
    f.clock += 3600 * 1000;
    auto slow = f.gog.reply;
    f.gog.reply = [slow](const auto& r) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return slow(r);
    };
    std::atomic<int> ok{0};
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([&] {
                if (auto t = f.auth->access_token(); t && t->reveal() == kAccess2) {
                    ok.fetch_add(1);
                }
            });
        }
    }
    CHECK(ok.load() == 4);
    CHECK(f.gog.count() == 2);  // logowanie + jedno odświeżenie
}

TEST_CASE("GogAuth: invalid_grant przy odswiezeniu - auth_required, zdarzenie, trwa po restarcie",
          "[fast][gog]") {
    Fixture f;
    f.login();
    CHECK_FALSE(f.auth->auth_required().has_value());
    f.clock += 3600 * 1000;
    f.gog.reply = [](const auto&) -> es::net::NetResult<es::net::Response> {
        return json_reply(400, R"({"error":"invalid_grant","error_description":"refresh token rejected"})");
    };
    CHECK(f.auth->access_token().error() == ErrorCode::gog_auth_required);
    const auto ev = f.auth->auth_required();
    REQUIRE(ev.has_value());
    CHECK(ev->since == f.clock);
    CHECK(ev->detail == "refresh token rejected");
    CHECK(f.auth->status().value().state == GogAccountState::auth_required);
    CHECK(f.auth->status().value().gog_user_id == "48628349957132247");
    CHECK(f.auth->access_token().error() == ErrorCode::gog_auth_required);
    CHECK(f.gog.count() == 2);  // bez kolejnych prób

    f.auth = f.make();
    CHECK(f.auth->auth_required().has_value());
    CHECK(f.auth->access_token().error() == ErrorCode::gog_auth_required);

    f.gog.reply = [](const auto&) -> es::net::NetResult<es::net::Response> {
        return json_reply(200, tokens(kAccess1, kRefresh1));
    };
    const std::string id = f.start();
    REQUIRE(f.auth->finish({id, {}, kCode}, kActor).has_value());  // ponowne logowanie kończy stan
    CHECK_FALSE(f.auth->auth_required().has_value());
    CHECK(f.auth->access_token().value().reveal() == kAccess1);
}

TEST_CASE("GogAuth: odlaczenie usuwa tokeny i stan", "[fast][gog]") {
    Fixture f;
    CHECK(f.auth->access_token().error() == ErrorCode::gog_auth_required);  // nigdy nie połączone
    f.login();
    REQUIRE(f.auth->disconnect(kActor).has_value());
    CHECK_FALSE(f.secrets.contains(GogAuth::kTokensSecret));
    const auto st = f.auth->status().value();
    CHECK(st.state == GogAccountState::disconnected);
    CHECK_FALSE(st.gog_user_id.has_value());
    CHECK(f.auth->access_token().error() == ErrorCode::gog_auth_required);
    CHECK(f.audit_text().find("gog.disconnect") != std::string::npos);
}

TEST_CASE("GogAuth: bialy znak na koncu wklejonego adresu nie psuje kodu", "[fast][gog]") {
    Fixture f;
    const std::string id = f.start();
    REQUIRE(
        f.auth
            ->finish({id, "https://embed.gog.com/on_login_success?origin=client&code=" + kCode + " \r\n", {}},
                     kActor)
            .has_value());
    const auto& sent = f.gog.requests.back();
    CHECK(sent.body.find("code=" + kCode + "&") != std::string::npos);
}

// Ręczny test na prawdziwym GOG (ukryty, `[.live]`), przed scaleniem 5a-2. Zmienne środowiska:
//   ES_GOG_REDIRECT_URL — adres końcowy z przeglądarki po zalogowaniu na adresie z `auth_url`
//   (https://embed.gog.com/on_login_success?origin=client&code=…; kod jest ważny krótko).
// Sprawdza wymianę kodu i odświeżenie tokenu POST-em. Tokeny trafiają do sejfu w katalogu tymczasowym, który
// test usuwa; nic nie jest wypisywane.
TEST_CASE("GogAuth [.live]: logowanie i odswiezenie na prawdziwym auth.gog.com", "[.live][gog]") {
    const auto env = [](const char* name) {
        std::string v;
        char* buf = nullptr;
        std::size_t n = 0;
        if (_dupenv_s(&buf, &n, name) == 0 && buf != nullptr) {
            v = buf;
            std::free(buf);  // NOLINT(cppcoreguidelines-no-malloc): bufor z _dupenv_s
        }
        return v;
    };
    const std::string redirect = env("ES_GOG_REDIRECT_URL");
    if (redirect.empty()) {
        SKIP("ustaw ES_GOG_REDIRECT_URL");
    }
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions o;
    o.allowed_hosts = {"auth.gog.com"};
    es::net::PublicHttpsClient http(std::move(o));
    std::int64_t offset = 0;
    const auto now = [&offset] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count() +
               offset;
    };
    GogAuth auth(db, secrets, [&http](const auto& r) { return http.send(r); }, now);

    const auto started = auth.start();
    REQUIRE(started.has_value());
    const auto finished = auth.finish({started->login_id, redirect, {}}, "local:live-test");
    INFO("finish: kod błędu " << (finished ? -1 : static_cast<int>(finished.error())));
    REQUIRE(finished.has_value());
    const auto st = auth.status().value();
    CHECK(st.state == GogAccountState::connected);
    CHECK(st.gog_user_id.has_value());
    const std::string first(auth.access_token().value().reveal());

    offset = 24LL * 60 * 60 * 1000;  // token „wygasł”: następne wołanie odświeża POST-em
    const auto refreshed = auth.access_token();
    INFO("refresh: kod błędu " << (refreshed ? -1 : static_cast<int>(refreshed.error())));
    REQUIRE(refreshed.has_value());
    CHECK(std::string(refreshed->reveal()) != first);
    CHECK(auth.status().value().state == GogAccountState::connected);
}

TEST_CASE("GogAuth: disconnect w trakcie odswiezania nie przywraca polaczenia (generation_)", "[fast][gog]") {
    Fixture f;
    f.login();
    f.clock += 3600 * 1000;
    std::atomic<bool> in_http{false};
    std::atomic<bool> proceed{false};
    auto slow = f.gog.reply;
    f.gog.reply = [&](const auto& r) {
        in_http.store(true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!proceed.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        return slow(r);
    };

    std::mutex db_mu;
    auto refresh_res = GogResult<SecretValue>(std::unexpected(ErrorCode::internal));
    std::jthread t([&] {
        const es::srv::app::DbLock lock(db_mu);
        refresh_res = f.auth->access_token();
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!in_http.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    if (!in_http.load()) {
        proceed.store(true);
        t.join();
        FAIL("refresh did not enter HTTP");
    }
    const auto disconnected = [&] {
        const es::srv::app::DbLock lock(db_mu);
        return f.auth->disconnect(kActor);
    }();
    proceed.store(true);
    t.join();
    REQUIRE(disconnected.has_value());

    CHECK_FALSE(refresh_res.has_value());
    CHECK(refresh_res.error() == ErrorCode::gog_auth_required);
    CHECK_FALSE(f.secrets.contains(GogAuth::kTokensSecret));
    CHECK(f.auth->status().value().state == GogAccountState::disconnected);
}
