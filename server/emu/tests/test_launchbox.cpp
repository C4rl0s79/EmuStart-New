// Opisy gier z ROM-ów z bazy LaunchBox (7-11): klucz tytułu, dopasowanie, zapis samych zmian, pobieranie.
#include "emu_fixture.hpp"

#include "es/srv/emu/description_match.hpp"
#include "es/srv/emu/launchbox.hpp"
#include "es/srv/emu/release_groups.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_store.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace es::srv::emu;
using namespace es::srv::emu::test;
namespace app = es::srv::app;
namespace infra = es::srv::infra;
namespace api = es::api;

namespace {

constexpr std::string_view kXml = R"(<?xml version="1.0" standalone="yes"?>
<LaunchBox>
  <Game><Name>The Legend of Zelda: A Link to the Past</Name><ReleaseDate>1991-11-21T00:00:00-08:00</ReleaseDate>
    <Overview>Link &amp; Zelda &lt;b&gt;x&lt;/b&gt;

Drugi akapit.
- lista</Overview><DatabaseID>10</DatabaseID><Platform>Super Nintendo Entertainment System</Platform>
    <MaxPlayers>2</MaxPlayers><Genres>Action; Adventure; Action</Genres><Developer>Nintendo</Developer><Publisher>Nintendo&#10;x</Publisher></Game>
  <Game><Name>Same Name</Name><DatabaseID>11</DatabaseID><Platform>Super Nintendo Entertainment System</Platform></Game>
  <Game><Name>Same Name</Name><ReleaseYear>1993</ReleaseYear><Overview>z opisem</Overview><DatabaseID>12</DatabaseID>
    <Platform>Super Nintendo Entertainment System</Platform></Game>
  <Game><Name>Inna nazwa</Name><Overview>po nazwie dodatkowej</Overview><DatabaseID>13</DatabaseID>
    <Platform>Super Nintendo Entertainment System</Platform><ReleaseYear>33</ReleaseYear></Game>
  <Game><Name>Only Genesis</Name><Overview>obca platforma</Overview><DatabaseID>14</DatabaseID>
    <Platform>Sega Genesis</Platform></Game>
  <GameAlternateName><AlternateName>Second Title</AlternateName><DatabaseID>13</DatabaseID></GameAlternateName>
</LaunchBox>)";

struct LaunchboxFixture : Fixture {
    fs::path xml = dir / "Metadata.xml";
    std::string zip;
    std::string etag = "\"v1\"";
    int pieces = 0;
    int heads = 0;
    bool offline = false;
    bool too_large = false;

    LaunchboxFixture() {
        write_xml(std::string(kXml));
        game(1, "snes", "Legend of Zelda, The - A Link to the Past");
        game(2, "snes", "Same Name");
        game(3, "snes", "Second Title (Europe)");
        game(4, "snes", "Only Genesis");
        net.send = [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
            namespace http = boost::beast::http;
            es::net::Response res;
            if (offline) {
                res.result(503);
                return res;
            }
            res.set(http::field::etag, etag);
            if (r.method == http::verb::head) {
                ++heads;
                res.result(200);
                res.set(http::field::content_length, std::to_string(zip.size()));
                return res;
            }
            ++pieces;
            if (too_large) {
                too_large = false;
                return std::unexpected(es::net::NetError{es::net::NetErrc::too_large, "odpowiedz za duza"});
            }
            const auto header = [&r](std::string_view name) {
                const auto it = std::ranges::find(r.headers, name, [](const auto& h) { return h.first; });
                return it == r.headers.end() ? std::string() : it->second;
            };
            if (header("If-Range") != etag) {
                res.result(200);
                res.body() = zip;
                return res;
            }
            const std::string range = header("Range").substr(6);
            const std::size_t from = std::stoull(range);
            const std::size_t to = std::stoull(range.substr(range.find('-') + 1));
            res.result(206);
            res.body() = zip.substr(from, to - from + 1);
            return res;
        };
    }
    void package(const std::string& id) {
        auto p = db.prepare(
            "INSERT INTO packages(id, kind) VALUES(?1, CASE WHEN ?1 LIKE 'core:%' THEN "
            "'emu_core' ELSE 'emulator' END)");
        auto v = db.prepare(
            "INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
            "VALUES(?1, randomblob(32), 'current', 1)");
        REQUIRE((p && v && p->bind_text(1, id) && p->step() && v->bind_text(1, id) && v->step()));
    }
    void write_xml(const std::string& body) {
        std::ofstream(xml, std::ios::binary) << body;
        write_zip(dir / "lb.zip", {{"Metadata.xml", body}});
        std::ifstream in(dir / "lb.zip", std::ios::binary);
        std::ostringstream all;
        all << in.rdbuf();
        zip = all.str();
    }
    void game(int id, const std::string& system, const std::string& title) {
        auto st = db.prepare(
            "INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at, deleted) "
            "VALUES(?1, 'emu', ?2, ?3, ?3, 0, 0, 0)");
        REQUIRE(st.has_value());
        REQUIRE(st->bind_int(1, id).has_value());
        REQUIRE(st->bind_text(2, system).has_value());
        REQUIRE(st->bind_text(3, title).has_value());
        REQUIRE(st->step().has_value());
    }
    LaunchboxImport import(std::int64_t now = 1000) {
        auto r = import_launchbox(db, xml, now);
        INFO((r ? std::string() : r.error()));
        REQUIRE(r.has_value());
        return *r;
    }
    std::string text(int id) {
        const auto d = infra::GameStore(db).descriptions(id);
        REQUIRE(d.has_value());
        return d->empty() ? std::string() : d->front().blocks_json;
    }
    std::string one(es::db::Sql sql) { return db.query_text(sql).value().value_or("NULL"); }
    // Całe zadanie aż do końca; zwraca ostatni stan.
    app::JobOutcome run(std::int64_t now) {
        infra::JobStore jobs(db);
        const auto id = jobs.enqueue(api::ServerJobKind::launchbox_sync, "", 0, now, now);
        REQUIRE(id.has_value());
        const auto job = jobs.find(*id);
        REQUIRE((job && *job));
        for (int i = 0; i < 50; ++i) {
            app::JobContext c(jobs, **job, now);
            const app::JobStep s = launchbox_step(c, db, net, extractor, dir / "launchbox", now);
            INFO(s.error);
            if (s.outcome != app::JobOutcome::more) {
                return s.outcome;
            }
        }
        return app::JobOutcome::fatal;
    }
};

}  // namespace

TEST_CASE("LaunchBox: klucz tytulu jak w EmustartNXT", "[fast][launchbox]") {
    CHECK(launchbox_key("Legend of Zelda, The - Ocarina of Time (USA) [!]") == "legendofzeldaocarinaoftime");
    CHECK(launchbox_key("The Legend of Zelda: Ocarina of Time") == "legendofzeldaocarinaoftime");
    CHECK(launchbox_key("Banjo & Kazooie") == launchbox_key("Banjo and Kazooie"));
    CHECK(launchbox_key("A Bug's Life") == "bugslife");
    CHECK(launchbox_key("Theme Park") == "themepark");
    CHECK(launchbox_key("\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80").empty());
    CHECK(launchbox_key("\xE3\x82\xBC\xE3\x83\xAB 2").empty());
    CHECK(launchbox_key("1942") == "1942");
    CHECK(launchbox_key(std::string(100'000, '(')).empty());
}

TEST_CASE("LaunchBox: dopasowanie, limity pol i zapis samych zmian", "[fast][launchbox]") {
    LaunchboxFixture f;
    const auto first = f.import();
    CHECK(first.games == 4);
    CHECK(first.matched == 3);
    CHECK(first.changed == 3);
    // Tekst jest zwykłym tekstem: znaczniki z opisu widać dosłownie, akapity są osobno.
    CHECK(f.text(1).contains("Link & Zelda <b>x</b>"));
    CHECK(f.text(1).contains("Drugi akapit."));
    CHECK(f.text(2).contains("z opisem"));
    CHECK(f.text(3).contains("po nazwie dodatkowej"));
    CHECK(f.text(4).empty());  // inna platforma
    const auto meta =
        infra::GameStore(f.db).meta(1).value().value();  // NOLINT(bugprone-unchecked-optional-access)
    CHECK(meta.developer == "Nintendo");
    CHECK_FALSE(meta.publisher.has_value());  // znak sterujący
    CHECK(meta.genres == std::vector<std::string>{"Action", "Adventure"});
    CHECK(meta.release_date == "1991-11-21");
    const auto listed =
        infra::LibraryStore(f.db).find_game(1).value().value();  // NOLINT(bugprone-unchecked-optional-access)
    CHECK(listed.genres == std::vector<std::string>{"Action", "Adventure"});
    CHECK(listed.players == 2);
    CHECK(f.one("SELECT year FROM games WHERE id = 1") == "1991");
    CHECK(f.one("SELECT year FROM games WHERE id = 2") == "1993");
    CHECK(f.one("SELECT year FROM games WHERE id = 3").empty());  // rok spoza zakresu

    const std::string rev = f.one("SELECT max(rev) FROM change_log");
    CHECK(f.import(2000).changed == 0);
    CHECK(f.one("SELECT max(rev) FROM change_log") == rev);
    CHECK(f.one("SELECT max(fetched_at) FROM descriptions") == "1000");

    // Gra, która przestała pasować, traci opis i rok.
    REQUIRE(f.db.execute("UPDATE games SET title = 'Zupelnie inna' WHERE id = 2").has_value());
    CHECK(f.import(3000).changed == 1);
    CHECK(f.text(2).empty());
    CHECK(f.one("SELECT year FROM games WHERE id = 2").empty());
}

TEST_CASE("8-70: administrator poprawia dopasowanie opisu", "[fast][launchbox]") {
    LaunchboxFixture f;
    REQUIRE(
        f.db.execute("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(2, 'emu', 'snes:02'), "
                     "(3, 'emu', 'snes:03')"));
    f.import();
    REQUIRE(f.text(2).contains("z opisem"));

    // Wyszukiwanie: cały tytuł najpierw, kolejność słów bez znaczenia, nazwa dodatkowa prowadzi do gry.
    auto found = find_description(f.db, "emu:snes:02", "").value();
    CHECK(found.title == "Same Name");
    CHECK_FALSE(found.manual);
    REQUIRE(found.items.size() == 2);
    found = find_description(f.db, "emu:snes:02", "past, the zelda (USA)").value();
    REQUIRE(found.items.size() == 1);
    CHECK(found.items[0] == api::DescriptionCandidate{10, "The Legend of Zelda: A Link to the Past", 1991});
    CHECK(find_description(f.db, "emu:snes:02", "second title").value().items.at(0).id == 13);
    CHECK(find_description(f.db, "emu:snes:02", "only genesis").value().items.empty());  // inny system
    CHECK(find_description(f.db, "emu:snes:99", "").error() == api::ErrorCode::not_found);
    CHECK(find_description(f.db, "gog:1", "").error() == api::ErrorCode::not_found);

    // Pozycja z listy: stary opis znika od razu, import daje nowy i nie rusza innych gier.
    REQUIRE(f.db.execute("INSERT INTO igdb_search(game, retry_at) VALUES('emu:snes:02', NULL)"));
    REQUIRE(set_description_match(f.db, "emu:snes:02", {"obojetnie", 13}, "device:1", 7).has_value());
    CHECK(f.text(2).empty());
    CHECK(f.one("SELECT count(*) FROM igdb_search") == "0");
    CHECK(f.one("SELECT title FROM description_match") == "Inna nazwa");  // nazwa z bazy, nie od klienta
    CHECK(f.one("SELECT detail FROM audit_log WHERE action = 'description.match'") ==
          "emu:snes:02 Inna nazwa");
    f.import(2000);
    CHECK(f.text(2).contains("po nazwie dodatkowej"));
    CHECK(f.text(3).contains("po nazwie dodatkowej"));
    CHECK(find_description(f.db, "emu:snes:02", "").value().manual);

    // Sama nazwa, pozycja spoza systemu i powrót do dopasowania automatycznego.
    CHECK(set_description_match(f.db, "emu:snes:02", {"x", 14}, "device:1", 8).error() ==
          api::ErrorCode::validation_failed);
    REQUIRE(set_description_match(f.db, "emu:snes:02", {"Legend of Zelda - A Link to the Past", {}},
                                  "device:1", 8)
                .has_value());
    f.import(3000);
    CHECK(f.text(2).contains("Drugi akapit"));
    REQUIRE(set_description_match(f.db, "emu:snes:02", {}, "device:1", 9).has_value());
    f.import(4000);
    CHECK(f.text(2).contains("z opisem"));
}

TEST_CASE("8-70: opis wraca po poprawce, ktora niczego nie zmienia", "[fast][launchbox]") {
    LaunchboxFixture f;
    REQUIRE(f.db.execute("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(2, 'emu', 'snes:02')"));
    CHECK(f.run(1000) == app::JobOutcome::done);
    const std::string before = f.text(2);
    REQUIRE_FALSE(before.empty());
    const auto set = [&](const api::DescriptionMatch& m) {
        REQUIRE(set_description_match(f.db, "emu:snes:02", m, "device:1", 1).has_value());
    };
    set({"Same Name", {}});  // ta sama nazwa co tytuł
    CHECK(f.run(2000) == app::JobOutcome::done);
    CHECK(f.text(2) == before);
    set({"Same Name", {}});  // drugi raz to samo
    CHECK(f.run(3000) == app::JobOutcome::done);
    CHECK(f.text(2) == before);
    set({"Inna", {}});  // poprawka i powrót, zanim ruszy zadanie
    set({});
    CHECK(f.run(4000) == app::JobOutcome::done);
    CHECK(f.text(2) == before);
}

TEST_CASE("8-70: poprawka w trakcie importu nie wraca do starego opisu", "[fast][launchbox]") {
    LaunchboxFixture f;
    REQUIRE(
        f.db.execute("WITH RECURSIVE n(i) AS (SELECT 100 UNION ALL SELECT i + 1 FROM n WHERE i < 1400) "
                     "INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at, deleted) "
                     "SELECT i, 'emu', 'snes', 'Same Name', 'same name', 0, 0, 0 FROM n"));
    REQUIRE(f.db.execute("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(1400, 'emu', 'snes:ff')"));
    bool once = true;
    REQUIRE(import_launchbox(f.db, f.xml, 1000, [&](std::size_t, std::size_t) {
                if (std::exchange(once, false)) {
                    REQUIRE(set_description_match(f.db, "emu:snes:ff", {"Nie ma takiej", {}}, "device:1", 1)
                                .has_value());
                }
            }).has_value());
    CHECK_FALSE(f.text(100).empty());
    CHECK(f.text(1400).empty());
    f.import(2000);
    CHECK(f.text(1400).empty());
}

TEST_CASE("LaunchBox: obcy albo uciety plik nie kasuje opisow", "[fast][launchbox]") {
    LaunchboxFixture f;
    f.import();
    for (const std::string& body :
         {std::string("<LaunchBox></LaunchBox>"), std::string("smieci"), std::string(),
          std::string(kXml.substr(0, 120)), std::string(kXml.substr(0, kXml.find("<Game><Name>Inna"))),
          std::string("<LaunchBox><Game><Name>Zupelnie nic</Name><DatabaseID>1</DatabaseID>"
                      "<Platform>Super Nintendo Entertainment System</Platform></Game></LaunchBox>")}) {
        std::ofstream(f.xml, std::ios::binary) << body;
        CHECK_FALSE(import_launchbox(f.db, f.xml, 5).has_value());
    }
    CHECK_FALSE(f.text(1).empty());
}

TEST_CASE("LaunchBox: zadanie pobiera raz, wznawia i odswieza po 7 dniach", "[fast][launchbox]") {
    constexpr std::int64_t kDay = std::int64_t{24} * 3600 * 1000;
    LaunchboxFixture f;
    f.offline = true;
    CHECK(f.run(1) == app::JobOutcome::retry);
    f.offline = false;
    CHECK(f.run(1) == app::JobOutcome::done);
    CHECK(f.pieces == 1);
    CHECK_FALSE(f.text(1).empty());
    CHECK_FALSE(fs::exists(f.dir / "launchbox" / "xml"));  // rozpakowany XML nie zostaje na dysku

    CHECK(f.run(kDay) == app::JobOutcome::done);  // nic nowego: bez sieci
    CHECK(f.heads == 1);
    f.game(5, "snes", "Inna nazwa");
    CHECK(f.run(2 * kDay) == app::JobOutcome::done);  // nowa gra: z paczki na dysku
    CHECK(f.pieces == 1);
    CHECK_FALSE(f.text(5).empty());

    CHECK(f.run(8 * kDay) == app::JobOutcome::done);  // ta sama paczka: tylko sprawdzenie
    CHECK(f.heads == 2);
    CHECK(f.pieces == 1);
    std::string body(kXml);
    body.replace(body.find("z opisem"), 8, "poprawka");
    f.write_xml(body);
    f.etag = "\"v2\"";
    CHECK(f.run(16 * kDay) == app::JobOutcome::done);
    CHECK(f.pieces == 2);
    CHECK(f.text(2).contains("poprawka"));
}

TEST_CASE("LaunchBox: paczka zmieniona w trakcie pobierania zaczyna sie od nowa", "[fast][launchbox]") {
    LaunchboxFixture f;
    f.too_large = true;
    infra::JobStore jobs(f.db);
    const auto id = jobs.enqueue(api::ServerJobKind::launchbox_sync, "", 0, 1, 1).value();
    const auto job = jobs.find(id).value().value();  // NOLINT(bugprone-unchecked-optional-access)
    app::JobContext c(jobs, job, 1);
    CHECK(launchbox_step(c, f.db, f.net, f.extractor, f.dir / "launchbox", 1).outcome ==
          app::JobOutcome::retry);
    f.etag = "\"v2\"";
    CHECK(launchbox_step(c, f.db, f.net, f.extractor, f.dir / "launchbox", 1).outcome ==
          app::JobOutcome::done);
    CHECK(f.heads == 2);  // nowa wersja, nie zapamiętana sprzed zmiany
}

TEST_CASE("LaunchBox: bez gier z ROM-ow nic nie jest pobierane", "[fast][launchbox]") {
    LaunchboxFixture f;
    REQUIRE(f.db.execute("UPDATE games SET deleted = 1").has_value());
    CHECK(f.run(1) == app::JobOutcome::done);
    CHECK(f.heads == 0);
}

// Prawdziwa paczka i KOPIA bazy serwera (ES_LB_DB, ES_LB_XML), uruchamiane ręcznie.
TEST_CASE("LaunchBox: prawdziwa baza", "[.real]") {
    const char* base = std::getenv("ES_LB_DB");  // NOLINT(concurrency-mt-unsafe)
    const char* xml = std::getenv("ES_LB_XML");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE((base != nullptr && xml != nullptr));
    auto db = es::db::Database::open(base);
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, infra::server_migrations(), infra::kApplicationId).has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    REQUIRE(seed_catalogs(*db, *systems, load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), *systems).value())
                .has_value());
    for (int i = 0; i < 2; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto r = import_launchbox(*db, xml, 1);
        REQUIRE(r.has_value());
        std::cerr << "gry " << r->games << ", dopasowane " << r->matched << ", zmienione " << r->changed
                  << ", " << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()
                  << " s\n";
    }
}

// Sama KOPIA bazy serwera (ES_LB_DB): ile wydań się łączy i jak długo to trwa.
TEST_CASE("Laczenie wydan: prawdziwa baza", "[.real]") {
    const char* base = std::getenv("ES_LB_DB");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(base != nullptr);
    auto db = es::db::Database::open(base);
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, infra::server_migrations(), infra::kApplicationId).has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    infra::LibraryStore library(*db);
    for (int i = 0; i < 2; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        auto tx = db->begin();
        REQUIRE((tx && group_releases(*db, library, *systems) && tx->commit()));
        std::cerr << "dolaczone wydania "
                  << db->query_text("SELECT count(*) FROM games WHERE main_id IS NOT NULL AND deleted = 0")
                         .value()
                         .value_or("?")
                  << ", " << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()
                  << " s\n";
    }
}

TEST_CASE("8-20: wydania jednej gry pod roznymi tytulami", "[fast][server][emu]") {
    LaunchboxFixture f;
    f.game(11, "snes", "Sand II");
    f.game(12, "snes", "Sand");
    f.game(13, "snes", "Wueste, The");
    f.game(14, "snes", "Quest");
    f.game(15, "nes", "Sand II");  // ta sama nazwa na innym systemie to inna gra
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name, regions_json) VALUES "
                         "(1, 11, 'snes', 'Sand II (Europe)', '[\"Europe\"]'), "
                         "(2, 12, 'snes', 'Sand (USA)', '[\"USA\"]'), "
                         "(3, 13, 'snes', 'Wueste, The (Germany)', '[\"Germany\"]'), "
                         "(4, 14, 'snes', 'Quest (USA)', '[\"USA\"]'), "
                         "(5, 15, 'nes', 'Sand II (USA)', '[\"USA\"]')")
                .has_value());
    const auto mains = [&f] {
        return f.one(
            "SELECT group_concat(id || '>' || main_id, ' ') FROM (SELECT id, main_id FROM games "
            "WHERE main_id IS NOT NULL ORDER BY id)");
    };
    SystemsCatalog list;
    REQUIRE(load_releases_json(
                R"({"systems": {"snes": [["sand", "sandii", "wueste"], ["quest", "quest2"]]}})", list)
                .has_value());
    infra::LibraryStore library(f.db);
    REQUIRE(group_releases(f.db, library, list));
    CHECK(mains() == "11>12 13>12");  // na liście stoi tytuł z USA
    const auto listed = library.snapshot(0, 100);
    REQUIRE(listed.has_value());
    CHECK(std::ranges::none_of(*listed, [](const auto& g) { return g.id == 11 || g.id == 13; }));
    const auto changes = library.changes_since(0, 1000);
    REQUIRE(changes.has_value());
    CHECK(std::ranges::none_of(*changes, [](const auto& c) { return c.id == 11 && c.game; }));

    const auto rev = library.server_rev().value();
    REQUIRE(group_releases(f.db, library, list));
    CHECK(library.server_rev().value() == rev);  // bez zmian nic nie idzie do klientów

    // Poprawiona lista rozdziela gry sama.
    SystemsCatalog fixed;
    REQUIRE(load_releases_json(R"({"systems": {"snes": [["sand", "sandii"]]}})", fixed).has_value());
    REQUIRE(group_releases(f.db, library, fixed));
    CHECK(mains() == "11>12");
    REQUIRE(f.db.execute("UPDATE games SET deleted = 1 WHERE id = 12").has_value());
    REQUIRE(group_releases(f.db, library, fixed));
    CHECK(mains().empty());

    CHECK_FALSE(load_releases_json(R"({"systems": {"snes": [["sand", 1]]}})", fixed).has_value());
    CHECK_FALSE(load_releases_json("[]", fixed).has_value());
}

TEST_CASE("8-75: wydania laczy tez LaunchBox, a poprawka administratora ma pierwszenstwo",
          "[fast][server][emu]") {
    LaunchboxFixture f;
    f.game(11, "snes", "Sand II");
    f.game(12, "snes", "Sand");
    f.game(13, "snes", "Wueste, The");
    f.game(14, "snes", "Quest");
    f.game(15, "snes", "Quest 2");
    f.game(16, "nes", "Sand");
    REQUIRE(f.db.execute("UPDATE games SET deleted = 1 WHERE id < 10").has_value());
    REQUIRE(f.db.execute("UPDATE games SET launchbox_id = CASE WHEN id IN (14, 15) THEN 8 ELSE 7 END")
                .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name, regions_json) "
                         "SELECT id, id, system_id, title, CASE id WHEN 11 THEN '[\"Europe\"]' WHEN 13 THEN "
                         "'[\"Germany\"]' ELSE '[\"USA\"]' END FROM games WHERE id > 10")
                .has_value());
    REQUIRE(f.db.execute("INSERT INTO game_ext_ids(game_id, source, ext_id) "
                         "SELECT id, 'emu', system_id || ':' || id FROM games WHERE id > 10")
                .has_value());
    const auto mains = [&f] {
        return f.one(
            "SELECT group_concat(id || '>' || main_id, ' ') FROM (SELECT id, main_id FROM games "
            "WHERE main_id IS NOT NULL ORDER BY id)");
    };
    SystemsCatalog list;
    infra::LibraryStore library(f.db);
    REQUIRE(group_releases(f.db, library, list));
    CHECK(mains() == "11>12 13>12");  // części z tego samego kraju i inny system zostają osobno

    const auto fix = [&](const char* game, const api::ReleaseFix& to) {
        return set_release_fix(f.db, library, list, game, to, "device:1", 5);
    };
    REQUIRE(fix("emu:snes:13", {}).has_value());
    CHECK(mains() == "11>12");
    REQUIRE(fix("emu:snes:13", {false, "emu:snes:14"}).has_value());
    CHECK(mains() == "11>12 13>14");
    REQUIRE(group_releases(f.db, library, list));  // kolejny skan nie cofa poprawki
    CHECK(mains() == "11>12 13>14");
    // Dołączone wydanie z USA nie zajmuje miejsca gry; poprawka w drugą stronę zastępuje poprzednią.
    REQUIRE(fix("emu:snes:12", {false, "emu:snes:11"}).has_value());
    CHECK(mains() == "12>11 13>14");
    REQUIRE(fix("emu:snes:11", {false, "emu:snes:12"}).has_value());
    CHECK(mains() == "11>12 13>14");
    // Rozłączona gra główna zostawia resztę razem.
    REQUIRE(fix("emu:snes:11", {true, {}}).has_value());
    REQUIRE(fix("emu:snes:13", {true, {}}).has_value());
    REQUIRE(fix("emu:snes:12", {}).has_value());
    CHECK(mains() == "13>11");
    REQUIRE(fix("emu:snes:12", {true, {}}).has_value());
    CHECK(mains() == "11>12 13>12");
    CHECK(f.one("SELECT count(*) FROM release_fix") == "0");
    // Gra docelowa znika z dysku: wydanie wraca do łączenia automatycznego, a poprawka czeka na jej powrót.
    REQUIRE(fix("emu:snes:13", {false, "emu:snes:14"}).has_value());
    REQUIRE(f.db.execute("UPDATE games SET deleted = 1 WHERE id = 14").has_value());
    REQUIRE(group_releases(f.db, library, list));
    CHECK(mains() == "11>12 13>12");
    REQUIRE(f.db.execute("UPDATE games SET deleted = 0 WHERE id = 14").has_value());
    REQUIRE(group_releases(f.db, library, list));
    CHECK(mains() == "11>12 13>14");
    // „Osobno” na grze głównej odłącza też to, co do niej dołączono.
    REQUIRE(fix("emu:snes:14", {}).has_value());
    CHECK(mains() == "11>12 13>12");
    REQUIRE(fix("emu:snes:14", {true, {}}).has_value());
    CHECK(f.one("SELECT detail FROM audit_log WHERE action = 'release.fix' ORDER BY id LIMIT 1") ==
          "emu:snes:13 -> osobno");

    CHECK(fix("emu:snes:99", {}).error() == api::ErrorCode::not_found);
    CHECK(fix("gog:1", {}).error() == api::ErrorCode::not_found);
    CHECK(fix("emu:snes:13", {false, "emu:snes:99"}).error() == api::ErrorCode::not_found);
    CHECK(fix("emu:snes:13", {false, "emu:snes:13"}).error() == api::ErrorCode::validation_failed);
    CHECK(fix("emu:snes:13", {false, "emu:nes:16"}).error() == api::ErrorCode::validation_failed);
}

TEST_CASE("8-76: ta sama gra z MAME i FBNeo to jeden kafelek", "[fast][server][emu]") {
    LaunchboxFixture f;
    f.game(21, "mame", "Street Fighter II");
    f.game(22, "fbneo", "Street Fighter II");
    f.game(23, "mame", "Quiz");
    f.game(24, "neogeo", "Street Fighter II");
    REQUIRE(
        f.db.execute(
                "INSERT INTO rom_variants(id, game_id, system_id, name, base_title, scan_key, tags) VALUES"
                "(1, 21, 'mame', 'SF2 · sf2', 'sf2', 'mame/sf2', 0), (2, 22, 'fbneo', 'SF2 · sf2ua', 'sf2', "
                "'sf2ua', "
                "0), (3, 23, 'mame', 'Quiz · quiz', 'quiz', 'quiz', 0), "
                "(4, 24, 'neogeo', 'SF2 · sf2', 'sf2', 'neogeo/sf2', 0)")
            .has_value());
    auto clone = f.db.prepare("UPDATE rom_variants SET tags = ?1 WHERE id = 2");
    REQUIRE((clone && clone->bind_int(1, api::mask_bit(api::RomVariantTag::alternate)) && clone->step()));
    REQUIRE(f.db.execute("INSERT INTO file_objects(id, vol_serial, size, mtime_ns, state) "
                         "VALUES(1, 1, 1, 1, 'changed')")
                .has_value());
    REQUIRE(f.db.execute(
                    "INSERT INTO rom_files(variant_id, pkg_path, object_id) SELECT id, scan_key || '.zip', 1 "
                    "FROM rom_variants")
                .has_value());
    REQUIRE(
        f.db.execute(
                "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'gracz', 'h', 'user', 0)")
            .has_value());
    infra::LibraryStore library(f.db);
    SystemsCatalog list;
    REQUIRE(group_releases(f.db, library, list));
    CHECK(f.one("SELECT group_concat(id || '>' || main_id) FROM games WHERE main_id IS NOT NULL") == "21>22");

    // FBNeo domyślnie, nawet gdy ma tylko klona; wersja z MAME mówi, skąd jest.
    const auto versions = list_game_variants(f.db, 1, 22).value().items;
    REQUIRE(versions.size() == 2);
    CHECK(versions[0].id == 2);
    CHECK_FALSE(versions[0].system_id.has_value());
    CHECK(versions[1].system_id == "mame");

    // Każda wersja ma emulatory swojej platformy i osobny wybór.
    for (const char* package : {"emu:mame:stable", "emu:retroarch:nightly", "core:fbneo:nightly"}) {
        f.package(package);
    }
    const auto fbneo = resolve_game_runtime(f.db, 1, 22);
    INFO((fbneo ? "" : fbneo.error().detail));
    REQUIRE(fbneo.has_value());
    CHECK(fbneo->system_id == "fbneo");
    REQUIRE(set_game_emulator_choice(f.db, 1, 22, fbneo->options.front().choice).has_value());
    REQUIRE(set_game_variant_choice(f.db, 1, 22, 1).has_value());
    const auto mame = resolve_game_runtime(f.db, 1, 22);
    INFO((mame ? "" : mame.error().detail));
    REQUIRE(mame.has_value());
    CHECK(mame->system_id == "mame");
    CHECK(mame->emulator == "emu:mame:stable");
    CHECK(mame->choice_source == api::RuntimeChoiceSource::default_);
    CHECK(mame->launch_profile.save_key != fbneo->launch_profile.save_key);
    REQUIRE(set_game_emulator_choice(f.db, 1, 22, mame->options.front().choice).has_value());
    CHECK(resolve_game_runtime(f.db, 1, 22)->choice_source == api::RuntimeChoiceSource::game);
    REQUIRE(set_game_variant_choice(f.db, 1, 22, std::nullopt).has_value());
    CHECK(resolve_game_runtime(f.db, 1, 22)->emulator == fbneo->emulator);
    CHECK(resolve_game_runtime(f.db, 1, 22)->choice_source == api::RuntimeChoiceSource::game);
}

// Klucze w pliku liczy skrypt; muszą być takie jak na serwerze, inaczej lista po cichu nic nie łączy.
TEST_CASE("8-20: lista z repozytorium pasuje do kluczy serwera", "[fast][server][emu]") {
    const auto s = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    const auto same = [&s](const char* system, const char* a, const char* b) {
        const auto& t = s.releases.at(system);
        return t.contains(launchbox_key(a)) && t.at(launchbox_key(a)) == t.at(launchbox_key(b));
    };
    CHECK(same("gba", "Mega Man Zero 2", "Rockman Zero 2"));
    CHECK(same("ps3", "Golden Compass, The", "Lyra no Bouken - Ougon no Rashinban"));
    CHECK(same("snes", "Final Fantasy II", "Final Fantasy IV"));
    CHECK_FALSE(same("snes", "Final Fantasy II", "Final Fantasy III"));
    for (const auto& [system, titles] : s.releases) {
        CHECK(s.find(system) != nullptr);
    }
}
