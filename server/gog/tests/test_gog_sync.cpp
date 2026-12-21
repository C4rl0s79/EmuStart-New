// Lista gier GOG i harmonogram sprawdzania buildów (5a-3): odświeżenie biblioteki, metadane wznawialnie,
// sloty (T-51), wybór buildu, 401 → odświeżenie tokenu, `/admin/gog/sync`, anulowanie zadań przy odłączeniu.
// Atrapa GOG to funkcja transportu, która zapisuje każde żądanie.
#include "fake_gog.hpp"

#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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
using namespace es_gog_test;

namespace {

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
    // 5d-7: synchronizacja sprawdziła grę → okresowe sprawdzenie za pełny interwał (domyślnie 7 dni).
    CHECK(f.col("SELECT next_check_at FROM gog_products WHERE product_id = '10'") ==
          std::to_string(f.clock + 7 * kDay));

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
    CHECK(f.job(*id).progress_phase == "plan");  // 5d-1: ostatnia faza bez grafik — buildy i plan gier
    CHECK(f.job(*id).progress_total > 0);
    CHECK(f.job(*id).progress_done == f.job(*id).progress_total);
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

TEST_CASE("GogSync: zmiana listy extras bez nowego buildu kolejkuje pobranie", "[fast][gog][extras]") {
    Fixture f;
    f.sync.set_ingest_ready([] { return true; });
    f.login();
    f.refresh_library();
    f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"400","generation":2,"branch":null}]})";
    f.gog.pages["https://api.gog.com/products/10?expand=downloads"] =
        R"({"downloads":{"bonus_content":[{"id":7,"name":"Manual","type":"manuals","files":[]}]}})";
    const auto ingests = [&] { return f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_ingest'"); };
    // Bez folderu extras faza extras jest pomijana: zmiana listy nie kolejkuje pobrania.
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(ingests() == "0");
    f.exec("INSERT INTO gog_extras_folder(id, path, set_at) VALUES(1, 'X:/extras', 0)");
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(ingests() == "1");
    // Lista zapisana (po pobraniu): kolejne sprawdzenie bez zmian nie kolejkuje.
    f.exec("DELETE FROM jobs WHERE kind = 'gog_ingest'");
    f.exec(
        "INSERT INTO gog_extras(product_id, extra_id, name, type, size, class, decision) "
        "VALUES('10', '7', 'Manual', 'manuals', 0, 'manual', 'pending')");
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(ingests() == "0");  // czeka na decyzję: bez pliku, bez pobierania
    // 5c-12: pozycja pobierana bez pliku (zaległa, np. po zmianie reguł) kolejkuje pobranie.
    f.exec("UPDATE gog_extras SET decision = 'include_admin', admin_override = 1");
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(ingests() == "1");
    // 5c-14: GOG nie wydaje pliku: bez ponawiania przy sprawdzaniu, do ręcznego pobrania gry.
    f.exec("DELETE FROM jobs WHERE kind = 'gog_ingest'");
    f.exec("UPDATE gog_extras SET unavailable = 1");
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(ingests() == "0");
    REQUIRE(f.sync.game_action("10", GogSync::GameAction::download).has_value());
    CHECK(f.col("SELECT unavailable FROM gog_extras") == "0");
    f.drain();
    CHECK(ingests() == "1");
}

TEST_CASE("GogSync 5d-7: posiadane gry w kolejnosci tytulow (synchronizacja i kolejka pobierania)",
          "[fast][gog]") {
    Fixture f;
    f.exec(
        "INSERT INTO gog_products(product_id, kind, owned, title) VALUES ('3', 'game', 1, 'beta'), "
        "('1', 'game', 1, 'Gamma'), ('2', 'game', 1, 'alfa'), ('4', 'game', 1, NULL), ('5', 'dlc', 1, "
        "'aaa')");
    CHECK(GogStore(f.db).owned_games().value() == std::vector<std::string>{"4", "2", "3", "1"});
}

TEST_CASE("GogSync: gog.auto_download - nowy build pobierany wedlug trybu", "[fast][gog]") {
    CHECK(GogSync::auto_ingest(2, false));
    CHECK(GogSync::auto_ingest(2, true));
    CHECK_FALSE(GogSync::auto_ingest(1, false));
    CHECK(GogSync::auto_ingest(1, true));
    CHECK_FALSE(GogSync::auto_ingest(0, false));
    CHECK_FALSE(GogSync::auto_ingest(0, true));

    Fixture f;
    f.sync.set_ingest_ready([] { return true; });
    f.login();
    f.refresh_library();
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"500","generation":2,"branch":null}]})";
    const auto ingests = [&] { return f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_ingest'"); };
    const auto check = [&] {
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
        f.drain();
    };
    SettingsStore settings(f.db);

    SECTION("wszystkie (domyslnie): niepobrana gra trafia do kolejki") {
        check();
        CHECK(ingests() == "1");
    }
    SECTION("tylko aktualizacje: niepobrana czeka, zmiana na wszystkie kolejkuje od razu") {
        REQUIRE(settings.set("gog.auto_download", 1).has_value());
        check();
        CHECK(ingests() == "0");
        CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '500'") == "new");
        REQUIRE(settings.set("gog.auto_download", 2).has_value());
        REQUIRE(f.sync.apply_auto_download().has_value());
        CHECK(ingests() == "1");
    }
    SECTION("tylko aktualizacje: pobrana gra z nowym buildem trafia do kolejki") {
        REQUIRE(settings.set("gog.auto_download", 1).has_value());
        f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
        check();
        CHECK(ingests() == "1");
    }
    SECTION("nic: ani nowa, ani aktualizacja; apply nie kolejkuje") {
        REQUIRE(settings.set("gog.auto_download", 0).has_value());
        f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
        check();
        CHECK(ingests() == "0");
        REQUIRE(f.sync.apply_auto_download().has_value());
        CHECK(ingests() == "0");
        REQUIRE(settings.set("gog.auto_download", 1).has_value());
        REQUIRE(f.sync.apply_auto_download().has_value());
        CHECK(ingests() == "1");  // aktualizacja pobranej gry
    }
    SECTION("bez magazynu GOG apply nic nie robi") {
        REQUIRE(settings.set("gog.auto_download", 0).has_value());
        check();
        f.sync.set_ingest_ready([] { return false; });
        REQUIRE(settings.set("gog.auto_download", 2).has_value());
        REQUIRE(f.sync.apply_auto_download().has_value());
        CHECK(ingests() == "0");
    }
}

TEST_CASE("GogSync: akcje na pojedynczej grze - pobierz, sprawdz, napraw, usun", "[fast][gog]") {
    using A = GogSync::GameAction;
    CHECK_FALSE(GogSync::auto_ingest(0, false, std::string("always")));  // 5d-3: „nic” wygrywa z „zawsze”
    CHECK(GogSync::auto_ingest(1, false, std::string("always")));
    CHECK_FALSE(GogSync::auto_ingest(2, true, std::string("never")));

    Fixture f;
    ContentStore content(f.dir.path / "store", f.db);
    f.sync.set_content(&content);
    f.sync.set_ingest_ready([] { return true; });
    f.login();
    SettingsStore settings(f.db);
    REQUIRE(settings.set("gog.auto_download", 0).has_value());
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"500","generation":2,"branch":null}]})";
    f.refresh_library();  // 5d-1: synchronizacja sprawdza też buildy
    const auto ingests = [&] {
        return f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_ingest' AND state <> 'cancelled'");
    };

    CHECK(f.sync.game_action("999", A::check).error() == ErrorCode::not_found);
    CHECK(f.sync.game_action("20", A::download).error() == ErrorCode::not_found);  // DLC

    SECTION("sprawdz: gog_check od razu, przy trybie nic bez pobierania") {
        const auto r = f.sync.game_action("10", A::check);
        REQUIRE(r.has_value());
        REQUIRE(r->job_ids.size() == 1);
        CHECK(f.job(r->job_ids.front()).kind == ServerJobKind::gog_check);
        f.drain();
        CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '500'") == "new");
        CHECK(ingests() == "0");
    }
    SECTION("pobierz bez znanego buildu: najpierw sprawdzenie, ono kolejkuje pobranie mimo trybu nic") {
        f.exec("DELETE FROM gog_builds_seen WHERE product_id = '10'");
        const auto pending = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).value();
        const auto r = f.sync.game_action("10", A::download);
        REQUIRE(r.has_value());
        REQUIRE(r->job_ids.size() == 1);
        CHECK(r->job_ids.front() == pending);
        CHECK(f.job(pending).priority == 2);
        CHECK(f.job(pending).kind == ServerJobKind::gog_check);
        CHECK(f.col("SELECT download_choice FROM gog_products WHERE product_id = '10'") == "always");
        f.drain();
        CHECK(ingests() == "1");
    }
    SECTION("pobierz ze znanym buildem: od razu gog_ingest") {
        REQUIRE(f.sync.game_action("10", A::check).has_value());
        f.drain();
        const auto r = f.sync.game_action("10", A::download);
        REQUIRE(r.has_value());
        CHECK(f.job(r->job_ids.front()).kind == ServerJobKind::gog_ingest);
    }
    SECTION("napraw: tylko pobrana gra, build wraca do new") {
        CHECK(f.sync.game_action("10", A::repair).error() == es::api::ErrorCode::conflict);
        f.exec(
            "INSERT INTO gog_builds_seen(product_id, build_id, os, generation, state) "
            "VALUES('10', '400', 'windows', 2, 'ingested')");
        f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
        REQUIRE(f.sync.game_action("10", A::repair).has_value());
        CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '400'") == "new");
        CHECK(ingests() == "1");
    }
    SECTION("usun: wersja wycofywana z laska, gra niepobrana i nie wraca przy trybie wszystkie") {
        f.exec(
            "INSERT INTO gog_builds_seen(product_id, build_id, os, generation, state) "
            "VALUES('10', '400', 'windows', 2, 'ingested')");
        f.exec("UPDATE gog_products SET current_build_id = '400' WHERE product_id = '10'");
        f.exec("INSERT INTO packages(id, kind) VALUES('gog:10', 'gog_game')");
        f.exec(
            "INSERT INTO package_versions(id, package_id, index_sha256, state, committed_at) "
            "VALUES(1, 'gog:10', zeroblob(32), 'current', 1)");
        f.exec("UPDATE packages SET current_version_id = 1 WHERE id = 'gog:10'");
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock + kDay, f.clock).has_value());

        const auto r = f.sync.game_action("10", A::remove);
        REQUIRE(r.has_value());
        CHECK(r->job_ids.empty());
        CHECK(f.col("SELECT state FROM package_versions WHERE id = 1") == "retiring");
        CHECK(f.col("SELECT retire_after FROM package_versions WHERE id = 1") ==
              std::to_string(f.clock + GogIngest::kGraceMs));
        CHECK(f.col("SELECT current_version_id FROM packages WHERE id = 'gog:10'") == "NULL");
        CHECK(f.col("SELECT current_build_id FROM gog_products WHERE product_id = '10'") == "NULL");
        CHECK(f.col("SELECT coalesce(state, '-') FROM gog_builds_seen WHERE build_id = '400'") == "-");
        CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_check' AND state = 'cancelled'") == "1");
        const auto rows = GogStore(f.db).games(100).value();
        const auto it = std::ranges::find(rows, std::string("10"), &GogGameRow::product_id);
        REQUIRE(it != rows.end());
        CHECK(it->state == es::api::GogGameState::excluded);

        REQUIRE(settings.set("gog.auto_download", 2).has_value());
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
        f.drain();
        REQUIRE(f.sync.apply_auto_download().has_value());
        CHECK(ingests() == "0");
    }
    SECTION("usun przy trwajacym pobieraniu: 409") {
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_ingest, "10", 0, f.clock, f.clock).has_value());
        REQUIRE(f.jobs.claim_due(f.clock).value().has_value());
        CHECK(f.sync.game_action("10", A::remove).error() == es::api::ErrorCode::conflict);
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

TEST_CASE("GogSync 5c-1c: POBIERZ zaklada magazyn GOG, inne akcje nie", "[fast][gog]") {
    using A = GogSync::GameAction;
    Fixture f;
    bool ready = false;
    int prepared = 0;
    f.sync.set_ingest_ready([&] { return ready; });
    f.login();
    f.refresh_library();
    CHECK(f.sync.game_action("10", A::download).error() == ErrorCode::conflict);  // bez prepare_store
    f.sync.set_prepare_store([&] {
        ++prepared;
        return false;  // np. trwa przejęcie archiwum GogGui
    });
    CHECK(f.sync.game_action("10", A::download).error() == ErrorCode::conflict);
    CHECK(f.sync.game_action("10", A::check).error() == ErrorCode::conflict);
    CHECK(prepared == 1);  // tylko POBIERZ
    f.sync.set_prepare_store([&] {
        ++prepared;
        ready = true;
        return true;
    });
    REQUIRE(f.sync.game_action("10", A::download).has_value());
    CHECK(prepared == 2);
    CHECK(f.sync.ingest_ready());
}

TEST_CASE("GogSync: reczne sprawdzenie przesuwa next_check o ustawiony interwal", "[fast][gog]") {
    Fixture f;
    f.login();
    f.refresh_library();
    const std::int64_t t0 = f.clock + kDay;
    f.clock = t0;
    const auto res = f.sync.sync(es::api::GogSyncRequest{ServerJobKind::gog_check, std::nullopt});
    REQUIRE(res.has_value());
    REQUIRE_FALSE(res->job_ids.empty());
    // Anulujemy zakolejkowane zadania ręczne i przesuwamy zegar o 2 dni (< domyślnych 7 dni):
    // tick() nie powinien zakolejkować żadnych nowych gog_check, bo next_check przesunęło się o pełny
    // interwał.
    REQUIRE(f.jobs.cancel_kind(ServerJobKind::gog_check, t0 + 1).has_value());
    f.clock = t0 + 2 * kDay;
    REQUIRE(f.sync.tick(f.clock).has_value());
    CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_check' AND state IN ('queued','running')") ==
          "0");
}

TEST_CASE("GogSync: reczne sprawdzenie (priority=1) nie kolejkuje gog_ingest przy auto_download=2",
          "[fast][gog]") {
    Fixture f;
    f.login();
    f.refresh_library();
    f.sync.set_ingest_ready([] { return true; });
    SettingsStore settings(f.db);
    REQUIRE(settings.set("gog.auto_download", 2).has_value());
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"500","generation":2,"branch":null}]})";
    // The manual request must also override an already queued automatic check.
    const auto pending = f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).value();
    const auto manual =
        f.sync.sync(es::api::GogSyncRequest{ServerJobKind::gog_check, std::vector<std::string>{"10"}});
    REQUIRE(manual.has_value());
    REQUIRE(manual->job_ids.size() == 1);
    CHECK(manual->job_ids.front() == pending);
    CHECK(f.job(pending).priority == 1);
    f.drain();
    CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_ingest'") == "0");

    // Okresowe sprawdzenie w tle (priority=0): dla auto_download=2 kolejkuje gog_ingest.
    f.gog.pages[builds_url("10")] = R"({"items":[{"build_id":"501","generation":2,"branch":null}]})";
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, "10", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(f.col("SELECT COUNT(*) FROM jobs WHERE kind = 'gog_ingest'") == "1");
}
