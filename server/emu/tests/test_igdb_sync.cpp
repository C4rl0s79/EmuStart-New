// 8-56: serwer rozpoznaje serie i daty swoich gier w IGDB (odpowiedzi testowe, bez sieci i kluczy).
#include "es/srv/emu/description_match.hpp"
#include "es/srv/emu/igdb_sync.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <utility>

using namespace es::srv;
namespace api = es::api;
namespace catalog = es::catalog;
namespace json = boost::json;

namespace {

constexpr std::int64_t kDay = 24LL * 3600 * 1000;

struct Igdb {
    es::db::Database db = es::db::Database::open_memory().value();
    std::set<std::string> asked;  // tytuły i numery z zapytań
    std::optional<catalog::ArtFail::Why> broken;
    bool wiki_down = false;
    std::function<void()> during;  // zdarzenie w trakcie zapytań
    emu::IgdbCovers covers;

    Igdb() {
        REQUIRE(es::db::migrate(db, infra::server_migrations(), infra::kApplicationId).has_value());
        run("INSERT INTO systems(id, name, kind) VALUES('snes', 'SNES', 'console')");
        run("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at, main_id) VALUES"
            "(1, 'emu', 'snes', 'Alfa', 'alfa', 0, 0, NULL), (2, 'gog', NULL, 'Beta', 'beta', 0, 0, NULL),"
            "(3, 'emu', 'snes', 'Nieznana', 'nieznana', 0, 0, NULL),"
            "(4, 'emu', 'snes', 'Alfa Japan', 'alfa', 0, 0, 1),"
            "(5, 'emu', 'snes', 'Znana', 'znana', 0, 0, NULL)");
        run("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(1, 'emu', 'snes:000000000000000a'), "
            "(2, 'gog', '77'),"
            "(3, 'emu', 'snes:000000000000000b'), (4, 'emu', 'snes:000000000000000c'), (5, 'emu', "
            "'snes:000000000000000d')");
        client("emu:snes:000000000000000d", {"Seria klienta"});
        run("INSERT INTO descriptions(game_id, source, lang, blocks_json, ref_state) SELECT id, 'launchbox', "
            "'en', '[{}]', 'none' FROM games");
    }
    void run(es::db::Sql sql) {
        const auto r = db.execute(sql);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.has_value());
    }
    // Wynik zapisany przez komputer gracza z własnym kluczem.
    void client(const std::string& game, const std::vector<std::string>& series) {
        REQUIRE(infra::MediaStore({}, db).save_series(1, {{{game, series, {}, 5, false}}}).has_value());
    }
    catalog::IgdbQuery query() {
        return [this](std::string_view endpoint,
                      const std::string& body) -> std::expected<json::array, catalog::ArtFail> {
            if (broken) {
                return std::unexpected(catalog::ArtFail{*broken, {}});
            }
            if (during) {
                std::exchange(during, nullptr)();
            }
            const auto has = [&](std::string_view s) { return body.find(s) != std::string::npos; };
            for (const char* t : {"Alfa Japan", "Znana", "Nieznana", "\"77\""}) {
                if (has(t)) {
                    asked.insert(t);
                }
            }
            const auto rows = [](std::string_view s) { return json::parse(s).as_array(); };
            if (endpoint == "external_games") {
                return rows(R"([{"uid":"77","game":20,"external_game_source":5},
                                {"uid":"77","game":20,"external_game_source":1}])");
            }
            if (endpoint == "collections") {
                return rows(R"([{"id":1,"name":"Seria","games":[10,20]}])");
            }
            if (endpoint == "collection_relations") {
                return has("(1)")
                           ? rows(R"([{"child_collection":1,"parent_collection":{"id":8,"name":"Swiat"}}])")
                           : json::array{};
            }
            if (has("where slug = (")) {
                return rows(R"([{"slug":"alfa","summary":"Opis <b>alfy</b>","storyline":"Fabula",
                                 "cover":{"id":1,"image_id":"co1"},
                                 "artworks":[{"id":3,"image_id":"ar1"},{"id":4,"image_id":"ar2"}]},
                                {"slug":"beta","cover":{"id":2,"image_id":"../zly"}}])");
            }
            if (has("where id = (20")) {
                return rows(
                    R"([{"id":20,"name":"Beta","slug":"beta","first_release_date":2000,"collections":[1]}])");
            }
            if (has("where name = (")) {
                return rows(
                    R"([{"id":10,"name":"Alfa","slug":"alfa","platforms":[19],"first_release_date":1000,
                                 "collections":[1]}])");
            }
            return json::array{};
        };
    }
    app::JobStep step(std::int64_t now, bool key = true) {
        infra::JobStore jobs(db);
        const auto id = jobs.enqueue(api::ServerJobKind::description_resolve, emu::kIgdbTarget, 0, now, now);
        REQUIRE(id.has_value());
        const auto job = jobs.find(*id);
        REQUIRE((job && *job));
        app::JobContext c(jobs, **job, now);
        return emu::igdb_step(
            c, db, key ? query() : catalog::IgdbQuery{},
            [this](const es::net::PublicRequest&) -> es::net::NetResult<es::net::Response> {
                if (wiki_down) {
                    return std::unexpected(es::net::NetError{});
                }
                es::net::Response res;
                res.result(200);
                res.body() = R"({"results":{"bindings":[]}})";
                return res;
            },
            now, covers);
    }
    std::string row(const std::string& target) {
        auto s = db.prepare("SELECT series || released FROM game_series WHERE user_id = 0 AND target = ?1");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, target).has_value());
        return s->step().value() ? s->column_text(0) : "brak";
    }
};

}  // namespace

TEST_CASE("8-56: serwer rozpoznaje serie i daty, znanych nie rusza", "[fast][igdb]") {
    Igdb f;
    CHECK(f.step(1000, false).outcome == app::JobOutcome::done);  // bez klucza nic nie robi
    CHECK(f.asked.empty());
    CHECK(f.row("gog:77") == "brak");

    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(f.row("emu:snes:000000000000000a") == R"(["Seria"]1000)");
    CHECK(f.row("gog:77") == R"(["Seria"]2000)");
    CHECK(f.row("series:Seria") == R"(["Swiat"]0)");
    CHECK(f.row("emu:snes:000000000000000b") == "[]0");
    CHECK(f.row("emu:snes:000000000000000d") == R"(["Seria klienta"]5)");
    CHECK(f.asked == std::set<std::string>{"Alfa Japan", "Nieznana", "\"77\""});  // bez znanej przez klienta

    f.asked.clear();
    CHECK(f.step(2000).outcome == app::JobOutcome::done);
    CHECK(f.asked.empty());
    // „Brak serii” wygasa po 30 dniach.
    CHECK(f.step(1000 + (30 * kDay)).outcome == app::JobOutcome::more);
    CHECK(f.asked == std::set<std::string>{"Nieznana"});
    // Serię znalazł w tym czasie komputer gracza: serwer już o nią nie pyta.
    f.client("emu:snes:000000000000000b", {"Znaleziona"});
    f.asked.clear();
    CHECK(f.step(1000 + (90 * kDay)).outcome == app::JobOutcome::done);
    CHECK(f.asked.empty());
    CHECK(f.row("emu:snes:000000000000000b") == R"(["Znaleziona"]5)");
}

TEST_CASE("8-56: awaria IGDB to nie brak serii", "[fast][igdb]") {
    Igdb f;
    f.broken = catalog::ArtFail::Why::unavailable;
    CHECK(f.step(1000).outcome == app::JobOutcome::retry);
    f.broken = catalog::ArtFail::Why::rejected;
    CHECK(f.step(2000).outcome == app::JobOutcome::fatal);
    CHECK(f.row("emu:snes:000000000000000b") == "brak");

    // Bez Wikidaty wynik jest niepełny: nic nie zapisuje i pyta ponownie po dobie.
    f.broken.reset();
    f.wiki_down = true;
    CHECK(f.step(3000).outcome == app::JobOutcome::more);
    CHECK(f.row("emu:snes:000000000000000a") == "brak");
    CHECK(f.row("emu:snes:000000000000000b") == "brak");
    CHECK(f.step(4000).outcome == app::JobOutcome::done);
    // W tym czasie serię zapisał komputer gracza: serwer już o nią nie pyta i jej nie zmienia.
    f.client("emu:snes:000000000000000a", {"Pelna", "Seria"});
    f.asked.clear();
    f.wiki_down = false;
    CHECK(f.step(3000 + kDay).outcome == app::JobOutcome::more);
    CHECK(f.row("emu:snes:000000000000000b") == "[]0");
    CHECK(f.row("emu:snes:000000000000000a") == R"(["Pelna","Seria"]5)");
    CHECK_FALSE(f.asked.contains("Alfa Japan"));
}

TEST_CASE("8-56: wynik gracza zapisany w czasie zapytan zostaje", "[fast][igdb]") {
    Igdb f;
    f.during = [&f] {
        f.client("emu:snes:000000000000000a", {"Pelna"});
        f.client("emu:snes:000000000000000b", {});  // bez serii, ale z datą
    };
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(f.row("emu:snes:000000000000000a") == R"(["Pelna"]5)");
    CHECK(f.row("emu:snes:000000000000000b") == "[]5");
    CHECK(f.row("gog:77") == R"(["Seria"]2000)");
}

TEST_CASE("8-58: tytuly Steam od klientow, limit i usuwanie", "[fast][igdb]") {
    Igdb f;
    infra::MediaStore media({}, f.db);
    const api::SeriesLookup ask{{{"steam:77", "Beta"}}};
    auto first = media.lookup_series(ask, 1000).value();
    CHECK((first.added && first.open && first.page.items.empty()));
    f.run("UPDATE games SET deleted = 1 WHERE source = 'gog'");  // odpowiedź testowa ma ten sam numer
    CHECK(f.step(2000).outcome == app::JobOutcome::more);
    const auto known = media.lookup_series(ask, 3000).value();
    CHECK_FALSE((known.added || known.open));
    REQUIRE(known.page.items.size() == 1);
    CHECK(known.page.items[0] ==
          api::GameSeries{"steam:77", std::vector<std::string>{"Seria"}, {}, 2000, false});

    // Najdawniej pytana ustępuje razem z wynikiem.
    f.run(
        "WITH RECURSIVE n(i) AS (SELECT 100000 UNION ALL SELECT i + 1 FROM n WHERE i < 119999) INSERT INTO "
        "igdb_titles SELECT 'steam:' || i, 'Gra', 5000 FROM n");
    REQUIRE(media.lookup_series({{{"steam:5", "Nowa"}}}, 6000));
    CHECK(f.db.query_text("SELECT count(*) FROM igdb_titles").value() == "20000");
    CHECK(f.row("steam:77") == "brak");
}

TEST_CASE("8-59: opis z IGDB tylko dla gry bez opisu", "[fast][igdb]") {
    Igdb f;
    f.run("DELETE FROM descriptions WHERE game_id IN (1, 5)");
    f.client("emu:snes:000000000000000a", {"Seria klienta"});  // znana seria nie zwalnia z pytania o opis
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(f.asked.contains("Znana"));
    CHECK(f.row("emu:snes:000000000000000a") == R"(["Seria klienta"]5)");
    const auto igdb = [&] {
        return f.db
            .query_text(
                "SELECT group_concat(game_id || ' ' || lang || ' ' || blocks_json) FROM descriptions "
                "WHERE source = 'igdb'")
            .value()
            .value_or("");
    };
    const std::string text = igdb();
    CHECK(text.starts_with("1 en "));
    CHECK(text.contains("Opis <b>alfy</b>"));  // znaczniki z IGDB to zwykły tekst
    CHECK(text.contains("Fabula"));
    f.asked.clear();
    CHECK(f.step(2000).outcome == app::JobOutcome::done);
    // Gra, której opisu IGDB nie ma, wraca po 30 dniach.
    CHECK(f.step(1000 + (30 * kDay)).outcome == app::JobOutcome::more);
    CHECK(f.asked.contains("Znana"));
    CHECK_FALSE(f.asked.contains("Alfa Japan"));
}

TEST_CASE("8-70: poprawka w trakcie zapytania do IGDB", "[fast][igdb]") {
    Igdb f;
    f.run("DELETE FROM descriptions WHERE game_id = 1");
    f.during = [&f] {
        REQUIRE(emu::set_description_match(f.db, "emu:snes:000000000000000a", {"Nieznana", {}}, "device:1", 1)
                    .has_value());
    };
    const auto count = [&](es::db::Sql sql) { return f.db.query_text(sql).value().value_or(""); };
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(count("SELECT count(*) FROM descriptions WHERE source = 'igdb'") == "0");
    CHECK(count("SELECT count(*) FROM igdb_search") == "0");  // nic nie zapamiętane: pyta jeszcze raz
    CHECK(f.step(2000).outcome == app::JobOutcome::more);
    CHECK(count("SELECT count(*) FROM descriptions WHERE source = 'igdb' AND game_id = 1") == "0");
}

TEST_CASE("8-83: tlo z IGDB tylko dla gry bez tla, takze od dostawcy", "[fast][igdb]") {
    Igdb f;
    const auto dir = std::filesystem::temp_directory_path() / "es-8-83";
    std::filesystem::remove_all(dir);
    infra::MediaStore store(dir, f.db);
    std::vector<std::string> urls;
    f.covers = {
        &store, [&](const std::string& url) -> es::imgdec::MediaResult<es::imgdec::ReencodedImage> {
            urls.push_back(url);
            es::imgdec::ReencodedImage img;
            img.mime = "image/webp";
            img.w = img.h = 1;
            img.variants.push_back({api::MediaVariant::orig, {static_cast<std::uint8_t>(urls.size())}});
            return img;
        }};
    const std::string hero = "https://images.igdb.com/igdb/image/upload/t_1080p/ar1.jpg";
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(std::ranges::contains(urls, hero));
    CHECK(f.db.query_text("SELECT group_concat(game_id || source || is_default) FROM game_media WHERE kind = "
                          "'background'")
              .value() == "1igdb1");
    // Gra z tłem od dostawcy nie dostaje drugiego.
    f.run("DELETE FROM game_media");
    f.run("DELETE FROM igdb_search");
    f.run(
        "INSERT INTO art_choice(user_id, target, kind, animated, provider, ref) VALUES"
        "(0, 'emu:snes:000000000000000a', 'hero', 0, 'steamgriddb', 'z')");
    urls.clear();
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK_FALSE(std::ranges::contains(urls, hero));
    std::filesystem::remove_all(dir);
}

TEST_CASE("8-83: za duzo zapytan to minuta przerwy, a nie nieudana proba", "[fast][igdb]") {
    Igdb f;
    f.broken = catalog::ArtFail::Why::limited;
    const auto step = f.step(1000);
    CHECK(step.outcome == app::JobOutcome::more);
    CHECK(step.delay_ms >= 60'000);
    CHECK(f.row("emu:snes:000000000000000b") == "brak");  // gry pytane jeszcze raz
    f.broken.reset();
    CHECK(f.step(70'000).outcome == app::JobOutcome::more);
    CHECK(f.row("emu:snes:000000000000000b") == "[]0");
}

TEST_CASE("8-60: okladka z IGDB tylko dla gry bez okladki", "[fast][igdb]") {
    Igdb f;
    const auto dir = std::filesystem::temp_directory_path() / "es-8-60";
    std::filesystem::remove_all(dir);
    infra::MediaStore store(dir, f.db);
    std::vector<std::string> urls;
    std::optional<es::imgdec::MediaErrc> fail = es::imgdec::MediaErrc::io_error;
    f.covers = {&store, [&](const std::string& url) -> es::imgdec::MediaResult<es::imgdec::ReencodedImage> {
                    urls.push_back(url);
                    if (fail) {
                        return std::unexpected(es::imgdec::MediaError{*fail, {}});
                    }
                    es::imgdec::ReencodedImage img;
                    img.mime = "image/webp";
                    img.w = img.h = 1;
                    img.variants.push_back({api::MediaVariant::orig, {1, 2, 3}});
                    return img;
                }};
    const auto linked = [&] {
        return f.db.query_text("SELECT group_concat(game_id || kind || source || is_default) FROM game_media")
            .value()
            .value_or("");
    };
    // Znana seria i opis nie zwalniają z pytania o okładkę; wspólna grafika dostawcy zwalnia, iiDB nie.
    f.client("emu:snes:000000000000000a", {"Seria klienta"});
    f.run(
        "INSERT INTO art_choice(user_id, target, kind, animated, provider, ref) VALUES"
        "(0, 'emu:snes:000000000000000d', 'cover', 0, 'libretro', 'x'),"
        "(0, 'emu:snes:000000000000000a', 'cover', 0, 'iidb', 'y'),"
        "(0, 'emu:snes:000000000000000a', 'hero', 0, 'steamgriddb', 'z'),"
        "(0, 'emu:snes:000000000000000d', 'hero', 0, 'steamgriddb', 'z')");

    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(urls ==
          std::vector<std::string>{
              "https://images.igdb.com/igdb/image/upload/t_cover_big_2x/co1.jpg"});  // zły numer pominięty
    CHECK_FALSE(f.asked.contains("Znana"));
    CHECK(linked().empty());

    // Awaria serwera obrazów: po dobie, nie po 30 dniach.
    fail.reset();
    CHECK(f.step(2000).outcome == app::JobOutcome::done);
    CHECK(f.step(1000 + kDay).outcome == app::JobOutcome::more);
    CHECK(linked() == "1coverigdb1");
    CHECK(f.row("emu:snes:000000000000000a") == R"(["Seria klienta"]5)");
    urls.clear();
    CHECK(f.step(2000 + kDay).outcome == app::JobOutcome::done);
    CHECK(f.step(1000 + (40 * kDay)).outcome == app::JobOutcome::more);  // pozostałe bez okładki
    CHECK(urls.empty());

    // Zapis pliku się nie udaje: opis i seria zostają, okładka wraca po dobie.
    std::filesystem::remove_all(dir);
    {
        std::ofstream(dir) << "to nie folder";
    }
    f.run("DELETE FROM game_media");
    f.run("DELETE FROM media_variants");
    f.run("DELETE FROM media");
    f.run("DELETE FROM igdb_search");
    f.run("DELETE FROM descriptions WHERE game_id = 1");
    CHECK(f.step(1000).outcome == app::JobOutcome::more);
    CHECK(linked().empty());
    CHECK(f.db.query_text("SELECT retry_at FROM igdb_search WHERE game = 'emu:snes:000000000000000a'")
              .value() == std::to_string(1000 + kDay));
    CHECK(f.db.query_text("SELECT source FROM descriptions WHERE game_id = 1").value() == "igdb");
    std::filesystem::remove_all(dir);
}
