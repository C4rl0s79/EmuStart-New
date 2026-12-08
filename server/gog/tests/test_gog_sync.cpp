// Lista gier GOG i harmonogram sprawdzania buildów (5a-3): odświeżenie biblioteki, metadane wznawialnie,
// sloty (T-51), wybór buildu, 401 → odświeżenie tokenu, `/admin/gog/sync`, anulowanie zadań przy odłączeniu.
// Atrapa GOG to funkcja transportu, która zapisuje każde żądanie.
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace es::srv::gog;
using namespace es::srv::infra;
using es::api::ErrorCode;
using es::api::ServerJobKind;
using es::api::ServerJobState;
namespace bhttp = boost::beast::http;

namespace {

// Wartości testowe atrapy, nie prawdziwe dane logowania.
const std::string kAccess1 = "dostep-pierwszy";
const std::string kAccess2 = "dostep-drugi";
const std::string kActor = "local:S-1-5-21-1";
constexpr std::int64_t kDay = 24LL * 60 * 60 * 1000;

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_gog_sync_" + std::to_string(std::random_device{}()));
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

es::net::Response reply(unsigned status, std::string body) {
    es::net::Response r{static_cast<bhttp::status>(status), 11};
    r.set(bhttp::field::content_type, "application/json");
    r.body() = std::move(body);
    r.prepare_payload();
    return r;
}

std::string tokens(const std::string& access) {
    return R"({"access_token":")" + access +
           R"(","expires_in":3600,"refresh_token":"odswiezenie","user_id":"48628349957132247"})";
}

// Atrapa GOG: odpowiedzi według adresu; `auth.gog.com/token` wydaje kolejne tokeny.
struct FakeGog {
    std::vector<es::net::PublicRequest> requests;
    std::map<std::string, std::vector<es::net::Response>> queued;  // adres → odpowiedzi jednorazowe
    std::map<std::string, std::string> pages;                      // adres → odpowiedź 200
    std::set<std::string> rejected_tokens;                         // token → 401
    int token_calls = 0;

    es::net::NetResult<es::net::Response> operator()(const es::net::PublicRequest& r) {
        requests.push_back(r);
        if (r.url == "https://auth.gog.com/token") {
            ++token_calls;
            return reply(200, tokens(token_calls == 1 ? kAccess1 : kAccess2));
        }
        if (r.method != bhttp::verb::get) {
            return reply(405, "{}");
        }
        const std::string bearer = bearer_of(r);
        if (bearer.empty() || rejected_tokens.contains(bearer)) {
            return reply(401, "{}");
        }
        if (auto it = queued.find(r.url); it != queued.end() && !it->second.empty()) {
            auto res = it->second.front();
            it->second.erase(it->second.begin());
            return res;
        }
        if (auto it = pages.find(r.url); it != pages.end()) {
            return reply(200, it->second);
        }
        return reply(404, "{}");
    }
    static std::string bearer_of(const es::net::PublicRequest& r) {
        for (const auto& [k, v] : r.headers) {
            if (k == "Authorization" && v.starts_with("Bearer ")) {
                return v.substr(7);
            }
        }
        return {};
    }
    std::size_t count(const std::string& url) const {
        std::size_t n = 0;
        for (const auto& r : requests) {
            n += r.url == url ? 1 : 0;
        }
        return n;
    }
};

std::string product_url(const std::string& pid) {
    return "https://api.gog.com/products/" + pid + "?expand=expanded_dlcs";
}
std::string builds_url(const std::string& pid) {
    return "https://content-system.gog.com/products/" + pid + "/os/windows/builds?generation=2";
}
const std::string kOwnedUrl = "https://embed.gog.com/user/data/games";

struct Fixture {
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    std::int64_t clock = 100 * kDay;
    FakeGog gog;
    GogTransport transport = [this](const es::net::PublicRequest& r) { return gog(r); };
    GogAuth auth{db, secrets, transport, [this] { return clock; }};
    GogApi api{auth, transport};
    JobStore jobs{db};
    GogSync sync{db, auth, api, jobs, [this] { return clock; }};
    es::srv::app::JobExecutor executor{jobs};

    Fixture() {
        executor.on(ServerJobKind::gog_library_refresh,
                    [this](es::srv::app::JobContext& c) { return sync.library_refresh(c); });
        executor.on(ServerJobKind::gog_check, [this](es::srv::app::JobContext& c) { return sync.check(c); });
        gog.pages[kOwnedUrl] = R"({"owned":[10,20,30,40]})";
        gog.pages[product_url("10")] =
            R"({"id":10,"title":"Gra","game_type":"game","expanded_dlcs":[{"id":20,"title":"Dodatek"}]})";
        gog.pages[product_url("20")] = R"({"id":20,"title":"Dodatek","game_type":"dlc"})";
        gog.pages[product_url("40")] = R"({"id":40,"title":"Pakiet","game_type":"pack"})";
        // 30: brak w API (404).
    }
    void login() {
        const auto s = auth.start();
        REQUIRE(s.has_value());
        REQUIRE(auth.finish({s->login_id, std::nullopt, std::string("kod")}, kActor).has_value());
    }
    // Wykonuje zadania do pustej kolejki (z terminem ≤ clock).
    int drain() {
        int n = 0;
        for (;;) {
            auto r = executor.run_one(clock);
            REQUIRE(r.has_value());
            if (!*r) {
                return n;
            }
            ++n;
            REQUIRE(n < 1000);
        }
    }
    void exec(es::db::Sql sql) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().has_value());
    }
    std::string col(es::db::Sql sql) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().value());
        return s->column_is_null(0) ? "NULL" : s->column_text(0);
    }
    JobRecord job(es::srv::domain::Id id) {
        auto j = jobs.find(id);
        REQUIRE(j.has_value());
        REQUIRE(j->has_value());
        return **j;
    }
    void refresh_library() {
        REQUIRE(jobs.enqueue(ServerJobKind::gog_library_refresh, "", 0, clock, clock).has_value());
        drain();
    }
};

}  // namespace

TEST_CASE("GogSync: odswiezenie biblioteki - posiadane, metadane, DLC gry", "[fast][gog]") {
    Fixture f;
    f.login();
    f.refresh_library();
    CHECK(f.col("SELECT group_concat(product_id || ':' || kind || ':' || owned, ',') FROM "
                "(SELECT * FROM gog_products ORDER BY product_id)") ==
          "10:game:1,20:dlc:1,30:unavailable:1,40:pack:1");
    CHECK(f.col("SELECT title FROM gog_products WHERE product_id = '10'") == "Gra");
    CHECK(f.col("SELECT base_product_id FROM gog_products WHERE product_id = '20'") == "10");
    CHECK(f.col("SELECT COUNT(*) FROM gog_products WHERE check_slot IS NULL OR next_check_at IS NULL") ==
          "0");

    // Token tylko w nagłówku, nigdy w adresie (R5-01); każde żądanie API ma nagłówek.
    for (const auto& r : f.gog.requests) {
        CHECK(r.url.find(kAccess1) == std::string::npos);
        if (r.method == bhttp::verb::get) {
            CHECK(FakeGog::bearer_of(r) == kAccess1);
        }
    }

    SECTION("produkt znikniety z konta - owned = 0, wiersz zostaje; metadane nie sa pobierane drugi raz") {
        f.gog.pages[kOwnedUrl] = R"({"owned":[10,20]})";
        f.clock += kDay;
        f.refresh_library();
        CHECK(f.col("SELECT group_concat(product_id || ':' || owned, ',') FROM "
                    "(SELECT * FROM gog_products ORDER BY product_id)") == "10:1,20:1,30:0,40:0");
        CHECK(f.gog.count(product_url("10")) == 1);
    }
    SECTION("status: liczniki i ostatnie odswiezenie") {
        const auto s = f.auth.status();
        REQUIRE(s.has_value());
        CHECK(s->products_owned == 4);
        CHECK(s->last_library_refresh_at == f.clock);
        CHECK(s->next_check_at.has_value());
    }
}

TEST_CASE("GogSync: metadane wznawiane po bledzie sieci bez powtarzania gotowych", "[fast][gog]") {
    Fixture f;
    f.login();
    f.gog.queued[product_url("40")].push_back(reply(503, "{}"));
    const auto id = f.jobs.enqueue(ServerJobKind::gog_library_refresh, "", 0, f.clock, f.clock);
    REQUIRE(id.has_value());
    f.drain();
    CHECK(f.job(*id).state == ServerJobState::retry_wait);
    CHECK(f.col("SELECT kind FROM gog_products WHERE product_id = '10'") == "game");
    CHECK(f.col("SELECT coalesce(kind, 'brak') FROM gog_products WHERE product_id = '40'") == "brak");
    f.clock = f.job(*id).next_run_at;
    f.drain();
    CHECK(f.job(*id).state == ServerJobState::completed);
    CHECK(f.col("SELECT kind FROM gog_products WHERE product_id = '40'") == "pack");
    CHECK(f.gog.count(product_url("10")) == 1);
    CHECK(f.gog.count(kOwnedUrl) == 1);
}

TEST_CASE("GogSync T-51: sloty rozlozone w okresie, najblizszy termin slotu", "[fast][gog]") {
    constexpr std::int64_t days = 7;
    std::set<std::int64_t> day_buckets;
    for (int i = 1; i <= 2000; ++i) {
        const std::int64_t slot = GogSync::slot_of(std::to_string(i), days);
        REQUIRE(slot >= 0);
        REQUIRE(slot < days * 24 * 60);
        day_buckets.insert(slot / (24 * 60));
    }
    CHECK(day_buckets.size() == days);
    CHECK(GogSync::slot_of("1207658924", days) == GogSync::slot_of("1207658924", days));

    const std::int64_t period = days * kDay;
    const std::int64_t from = 1000 * kDay + 12345;
    const std::int64_t slot = GogSync::slot_of("1207658924", days);
    const std::int64_t t = GogSync::slot_time(slot, days, from);
    CHECK(t >= from);
    CHECK(t < from + period);
    CHECK(t % period == slot * 60'000);
    CHECK(GogSync::slot_time(slot, days, t) == t);
    CHECK(GogSync::slot_time(slot, days, t + 1) == t + period);
    CHECK(GogSync::kMinCheckIntervalDays >= 1);
}

TEST_CASE("GogSync: takt kolejkuje biblioteke i gry z terminem, przesuwa termin", "[fast][gog]") {
    Fixture f;
    SECTION("konto niepolaczone: nic nie trafia do kolejki") {
        REQUIRE(f.sync.tick(f.clock).has_value());
        CHECK(f.col("SELECT COUNT(*) FROM jobs") == "0");
    }
    SECTION("polaczone") {
        f.login();
        REQUIRE(f.sync.tick(f.clock).has_value());
        CHECK(f.col("SELECT group_concat(kind) FROM jobs") == "gog_library_refresh");
        f.drain();
        // Gra 10 z terminem teraz: następny takt (po minucie) kolejkuje jej sprawdzenie.
        f.exec("UPDATE gog_products SET next_check_at = 0 WHERE product_id = '10'");
        REQUIRE(f.sync.tick(f.clock + 1000).has_value());  // przed upływem minuty: bez pracy
        CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_check'") == "0");
        f.clock += GogSync::kTickMs;
        REQUIRE(f.sync.tick(f.clock).has_value());
        CHECK(f.col("SELECT group_concat(target) FROM jobs WHERE kind = 'gog_check'") == "10");
        const std::int64_t next =
            std::stoll(f.col("SELECT next_check_at FROM gog_products WHERE product_id='10'"));
        CHECK(next > f.clock);
        CHECK(next <= f.clock + 7 * kDay);
        // Biblioteka odświeżona przed chwilą: bez nowego zadania odświeżenia.
        CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_library_refresh'") == "1");
    }
}

TEST_CASE("GogSync: sprawdzenie - build bez galezi, generacja, stan new", "[fast][gog]") {
    Fixture f;
    f.login();
    f.refresh_library();
    f.gog.pages[builds_url("10")] =
        R"({"total_count":3,"count":3,"items":[)"
        R"({"build_id":"300","generation":2,"branch":"beta","date_published":"2024-02-01T10:00:00+0000"},)"
        R"({"build_id":"200","generation":1,"branch":null,"date_published":"2023-05-15T13:12:47+0000"},)"
        R"({"build_id":"100","generation":1,"branch":null}]})";
    const auto id = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock);
    REQUIRE(id.has_value());
    f.drain();
    CHECK(f.job(*id).state == ServerJobState::completed);
    CHECK(f.col("SELECT group_concat(build_id || ':' || coalesce(state, '-') || ':' || coalesce(branch, "
                "'-'), ',') "
                "FROM (SELECT * FROM gog_builds_seen ORDER BY build_id)") == "100:-:-,200:new:-,300:-:beta");
    CHECK(f.col("SELECT date_published FROM gog_builds_seen WHERE build_id = '200'") == "1684156367000");
    CHECK(f.col("SELECT generation || ':' || last_checked_at || ':' || coalesce(last_error, '-') "
                "FROM gog_products WHERE product_id = '10'") == "1:" + std::to_string(f.clock) + ":-");

    SECTION("build juz biezacy: bez stanu new") {
        f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
        f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"400","generation":2,"branch":null}]})";
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
        f.drain();
        CHECK(f.col("SELECT coalesce(state, '-') FROM gog_builds_seen WHERE build_id = '400'") == "-");
    }
    SECTION("brak buildow Windows: blad w produkcie, zadanie zakonczone") {
        f.gog.pages.erase(builds_url("10"));
        const auto again = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock);
        REQUIRE(again.has_value());
        f.drain();
        CHECK(f.job(*again).state == ServerJobState::completed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") == "brak buildu Windows");
    }
    SECTION("DLC nie jest sprawdzane osobno") {
        const std::size_t before = f.gog.requests.size();
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "20", 0, f.clock, f.clock).has_value());
        f.drain();
        CHECK(f.gog.requests.size() == before);
    }
}

TEST_CASE("GogSync: 401 - odswiezenie tokenu i powtorka, drugi 401 - auth_required", "[fast][gog]") {
    Fixture f;
    f.login();
    f.refresh_library();
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"1","generation":2}]})";
    f.gog.rejected_tokens.insert(kAccess1);
    const auto id = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock);
    REQUIRE(id.has_value());
    f.drain();
    CHECK(f.job(*id).state == ServerJobState::completed);
    CHECK(f.gog.token_calls == 2);  // logowanie + wymuszone odświeżenie
    CHECK(FakeGog::bearer_of(f.gog.requests.back()) == kAccess2);

    f.gog.rejected_tokens.insert(kAccess2);
    const auto again = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock);
    REQUIRE(again.has_value());
    f.drain();
    CHECK(f.job(*again).state == ServerJobState::failed);
    CHECK(f.auth.auth_required().has_value());
    CHECK(f.col("SELECT state FROM gog_account") == "auth_required");
}

TEST_CASE("GogSync: /admin/gog/sync i anulowanie zadan przy odlaczeniu", "[fast][gog]") {
    Fixture f;
    using es::api::GogSyncRequest;
    CHECK(f.sync.sync(GogSyncRequest{ServerJobKind::gog_library_refresh, std::nullopt}).error() ==
          ErrorCode::gog_auth_required);
    f.login();
    f.refresh_library();

    const auto lib = f.sync.sync(GogSyncRequest{ServerJobKind::gog_library_refresh, std::nullopt});
    REQUIRE(lib.has_value());
    REQUIRE(lib->job_ids.size() == 1);
    // To samo zadanie w kolejce: ten sam id, bez duplikatu.
    CHECK(f.sync.sync(GogSyncRequest{ServerJobKind::gog_library_refresh, std::nullopt})->job_ids ==
          lib->job_ids);

    CHECK(f.sync.sync(GogSyncRequest{ServerJobKind::gog_check, std::vector<std::string>{"20"}}).error() ==
          ErrorCode::validation_failed);  // DLC
    CHECK(f.sync.sync(GogSyncRequest{ServerJobKind::gog_check, std::vector<std::string>{"999"}}).error() ==
          ErrorCode::validation_failed);  // nieposiadany
    const auto all = f.sync.sync(GogSyncRequest{ServerJobKind::gog_check, std::nullopt});
    REQUIRE(all.has_value());
    CHECK(all->job_ids.size() == 1);
    CHECK(f.job(all->job_ids[0]).target == "10");

    REQUIRE(f.sync.disconnect(kActor).has_value());
    CHECK(f.job(lib->job_ids[0]).state == ServerJobState::cancelled);
    CHECK(f.job(all->job_ids[0]).state == ServerJobState::cancelled);
    CHECK(f.col("SELECT state FROM gog_account") == "disconnected");
}

TEST_CASE("GogSync: DTO GogSyncRequest wedlug kontraktu", "[fast][gog]") {
    using es::api::parse_gog_sync_request;
    const auto ok = parse_gog_sync_request(R"({"job":"gog_check","product_ids":["1","2"]})");
    REQUIRE(ok.has_value());
    CHECK(ok->product_ids == std::vector<std::string>{"1", "2"});
    CHECK(parse_gog_sync_request(es::api::to_json(*ok)).value() == *ok);
    CHECK_FALSE(parse_gog_sync_request(R"({"job":"gc"})").has_value());
    CHECK_FALSE(parse_gog_sync_request(R"({"job":"gog_library_refresh","product_ids":["1"]})").has_value());
    CHECK_FALSE(parse_gog_sync_request(R"({"job":"gog_check","product_ids":["1","1"]})").has_value());
    CHECK_FALSE(parse_gog_sync_request(R"({"job":"gog_check","product_ids":["x1"]})").has_value());
    CHECK(es::api::parse_jobs_created(R"({"job_ids":[1,2]})").value().job_ids ==
          std::vector<std::int64_t>{1, 2});
}

// Ręczny test na prawdziwym GOG (ukryty, `[.live]`), przed scaleniem 5a-3. Zmienna środowiska
// ES_GOG_REDIRECT_URL jak w teście `[.live]` GogAuth. Sprawdza adresy i format odpowiedzi API: lista
// posiadanych, metadane produktów (do pierwszej gry, najwyżej 30 zapytań), buildy Windows tej gry. Wypisuje
// tylko liczby; tokeny trafiają do sejfu w katalogu tymczasowym, który test usuwa.
TEST_CASE("GogSync [.live]: lista posiadanych i buildy gry na prawdziwym GOG", "[.live][gog][sync]") {
    std::string redirect;
    {
        char* buf = nullptr;
        std::size_t n = 0;
        if (_dupenv_s(&buf, &n, "ES_GOG_REDIRECT_URL") == 0 && buf != nullptr) {
            redirect = buf;
            std::free(buf);  // NOLINT(cppcoreguidelines-no-malloc): bufor z _dupenv_s
        }
    }
    if (redirect.empty()) {
        SKIP("ustaw ES_GOG_REDIRECT_URL");
    }
    INFO("biale znaki na koncu adresu: "
         << (std::isspace(static_cast<unsigned char>(redirect.back())) != 0 ? "tak" : "nie"));
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions o;
    o.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
    o.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(o));
    const GogTransport transport = [&http](const es::net::PublicRequest& r) { return http.send(r); };
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    };
    GogAuth auth(db, secrets, transport, now);
    GogApi api(auth, transport);

    const auto started = auth.start();
    REQUIRE(started.has_value());
    INFO("adres ma parametr code=: " << (redirect.find("code=") != std::string::npos ? "tak" : "nie"));
    const auto finished = auth.finish({started->login_id, redirect, {}}, "local:live-test");
    INFO("finish: " << (finished ? "ok" : std::string(es::api::to_string(finished.error()))) << ", "
                    << auth.status().value().last_error.value_or("bez odpowiedzi GOG"));
    REQUIRE(finished.has_value());

    const auto owned = api.owned();
    INFO("owned: kod błędu " << (owned ? -1 : static_cast<int>(owned.error())));
    REQUIRE(owned.has_value());
    REQUIRE_FALSE(owned->empty());
    WARN("posiadanych produktow: " << owned->size());

    std::optional<std::string> game;
    int asked = 0;
    int missing = 0;
    for (const std::string& pid : *owned) {
        if (asked++ == 30) {
            break;
        }
        const auto info = api.product(pid);
        INFO("product: kod błędu " << (info ? -1 : static_cast<int>(info.error())));
        REQUIRE(info.has_value());
        if (!*info) {
            ++missing;
            continue;
        }
        if ((*info)->kind == "game") {
            CHECK((*info)->title.has_value());
            game = pid;
            WARN("pierwsza gra po " << asked << " zapytaniach (bez produktu w API: " << missing
                                    << "), DLC: " << (*info)->dlc_ids.size());
            break;
        }
    }
    REQUIRE(game.has_value());
    const auto builds = api.builds(*game);
    INFO("builds: kod błędu " << (builds ? -1 : static_cast<int>(builds.error())));
    REQUIRE(builds.has_value());
    const auto* picked = GogApi::pick(*builds);
    WARN("buildow Windows: " << builds->size() << ", wybrany: "
                             << (picked == nullptr
                                     ? std::string("brak")
                                     : "generacja " + std::to_string(picked->generation) +
                                           (picked->date_published ? ", z data" : ", bez daty")));
    CHECK(picked != nullptr);
}
