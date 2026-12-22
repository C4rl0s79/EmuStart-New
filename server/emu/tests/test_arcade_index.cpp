#include "emu_fixture.hpp"

#include "es/common/path.hpp"
#include "es/srv/emu/arcade_index.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/runtime_service.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace es::srv::emu;
using namespace es::srv::emu::test;

namespace {

void write(const fs::path& file, const std::string& body) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << body;
}

const std::string kMame = R"(<?xml version="1.0"?>
<!DOCTYPE mame [ <!ELEMENT mame (machine+)> ]>
<mame build="0.289">
  <machine name="qsound" isdevice="yes" runnable="no"><description>QSound</description></machine>
  <machine name="neogeo" isbios="yes"><description>Neo-Geo MV-6F</description></machine>
  <machine name="mslug" romof="neogeo"><description>Metal Slug - Super Vehicle-001</description></machine>
  <machine name="sf2" sourcefile="capcom/cps1.cpp"><description>Street Fighter II: The World Warrior (World 910522)</description></machine>
  <machine name="sf2ua" cloneof="sf2" romof="sf2"><description>Street Fighter II: The World Warrior (USA 910206)</description></machine>
  <machine name="88games"><description>&apos;88 Games &amp; More</description></machine>
</mame>)";
const std::string kFbneo = R"(<datafile><header><name>x</name></header>
  <game name="sf2"><description>inna nazwa</description></game>
  <game isbios="yes" name="pgm"><description>PGM</description></game>
  <game name="sf2pp" cloneof="sf2" romof="sf2"><description>Street Fighter II Plus Plus (Hack)</description></game>
</datafile>)";

struct ArcadeFixture : Fixture {
    ArcadeFixture() {
        asset = "mame0289lx.zip";
        write(dir / "fbneo.xml", kFbneo);
        write_zip(dir / "mame.zip", {{"mame0289.xml", kMame}});
        files["FBNeo"] = dir / "fbneo.xml";
        files[asset] = dir / "mame.zip";
        auto ins = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
        REQUIRE(ins->bind_text(1, es::common::utf8_of(dir / "roms")).has_value());
        REQUIRE(ins->step().has_value());
    }
    std::string refresh(std::int64_t now) {
        auto r = refresh_arcade_index(db, net, extractor, dir / "arcade", now);
        return r ? *r : "blad: " + r.error();
    }
    void scan(std::int64_t now) {
        const auto r = scan_rom_root(db, 1, dir / "roms", systems, now);
        INFO((r ? "" : r.error()));
        REQUIRE(r.has_value());
    }
    std::string text(es::db::Sql sql) {
        auto st = db.prepare(sql);
        REQUIRE(st.has_value());
        std::string out;
        while (st->step().value()) {
            out += (out.empty() ? "" : "|") + st->column_text(0);
        }
        return out;
    }
};

}  // namespace

TEST_CASE("6b-10c: lista MAME i FinalBurn Neo - nazwy, rodzic, BIOS, zaleznosci", "[fast][server][emu]") {
    ArcadeFixture f;
    REQUIRE(f.refresh(1000) == "8 zestawów");
    const auto sets = load_arcade_sets(f.db).value();
    CHECK(sets.at("88games").title == "'88 Games & More");
    CHECK(sets.at("sf2").title == "Street Fighter II: The World Warrior (World 910522)");  // MAME przed FBNeo
    CHECK(sets.at("sf2pp").parent == "sf2");
    CHECK(sets.at("neogeo").support);
    CHECK(sets.at("qsound").support);
    CHECK_FALSE(sets.at("mslug").support);
    CHECK(arcade_dependencies(sets, "mslug") == std::vector<std::string>{"neogeo"});
    CHECK(arcade_dependencies({{"a", {"A", "", "b", false}}, {"b", {"B", "", "a", false}}}, "a") ==
          std::vector<std::string>{"b"});  // pętla w danych

    write(f.dir / "zly.xml", "<html>");
    CHECK_FALSE(read_arcade_xml(f.dir / "zly.xml").has_value());
    // Element na granicy bloku odczytu (1 MiB).
    write(f.dir / "duzy.xml", std::string((std::size_t{1} << 20U) - 5, ' ') + kMame);
    CHECK(read_arcade_xml(f.dir / "duzy.xml").value().size() == 6);
}

TEST_CASE("6b-10c: jedna lista zawodzi - druga dziala, poprzedni indeks zostaje, proba za dobe",
          "[fast][server][emu]") {
    ArcadeFixture f;
    write(f.dir / "roms" / "mame" / "sf2.zip", "x");
    f.scan(1000);
    CHECK(arcade_index_due(f.db, 1000).value());
    REQUIRE(f.refresh(1000) == "8 zestawów");
    constexpr std::int64_t kDay = 86'400'000;
    CHECK_FALSE(arcade_index_due(f.db, 1000 + 29 * kDay).value());
    CHECK(arcade_index_due(f.db, 1000 + 30 * kDay).value());

    write(f.dir / "mame.zip", "uszkodzona");
    CHECK(f.refresh(2000).starts_with("3 zestawów; MAME: "));
    CHECK(load_arcade_sets(f.db).value().size() == 8);
    CHECK_FALSE(arcade_index_due(f.db, 2000 + kDay - 1).value());
    CHECK(arcade_index_due(f.db, 2000 + kDay).value());

    write(f.dir / "fbneo.xml", "404");
    CHECK(f.refresh(3000).starts_with("blad: "));
    CHECK(load_arcade_sets(f.db).value().size() == 8);
    CHECK_FALSE(fs::exists(f.dir / "arcade"));
}

TEST_CASE("6b-10c: bez gier z automatow lista nie jest potrzebna", "[fast][server][emu]") {
    ArcadeFixture f;
    write(f.dir / "roms" / "snes" / "Zelda (USA).sfc", "x");
    f.scan(1000);
    CHECK_FALSE(arcade_index_due(f.db, 1000).value());
}

TEST_CASE("6b-10c: skan - pelne nazwy, klony jako wersje, BIOS ukryty i dolaczony do gry",
          "[fast][server][emu]") {
    ArcadeFixture f;
    const fs::path mame = f.dir / "roms" / "mame";
    write(mame / "SF2.zip", "rodzic");
    write(mame / "sf2ua.zip", "klon");
    write(mame / "sub" / "mslug.zip", "gra");
    write(mame / "neogeo.zip", "bios");
    write(mame / "nieznany.zip", "?");
    f.scan(1000);
    CHECK(f.text("SELECT title FROM games WHERE deleted = 0 ORDER BY title") ==
          "SF2|mslug|neogeo|nieznany|sf2ua");

    REQUIRE(f.refresh(1000) == "8 zestawów");
    f.scan(2000);
    CHECK(f.text("SELECT title FROM games WHERE deleted = 0 ORDER BY title") ==
          "Metal Slug - Super Vehicle-001|Street Fighter II: The World Warrior|nieznany");
    CHECK(f.text("SELECT name FROM rom_variants WHERE base_title = 'sf2' ORDER BY name") ==
          "Street Fighter II: The World Warrior (USA 910206) · sf2ua|"
          "Street Fighter II: The World Warrior (World 910522) · sf2");
    CHECK(f.text("SELECT f.pkg_path FROM rom_files f JOIN rom_variants v ON v.id = f.variant_id "
                 "WHERE v.base_title = 'mslug' ORDER BY 1") == "sub/mslug.zip|sub/neogeo.zip");
    CHECK(f.text("SELECT f.pkg_path FROM rom_files f JOIN rom_variants v ON v.id = f.variant_id "
                 "WHERE v.name LIKE '%sf2ua' ORDER BY 1") == "SF2.zip|sf2ua.zip");

    // Domyślnie zestaw główny, także gdy klon ma niższy numer wersji.
    REQUIRE(f.db.execute("INSERT INTO users(id, login, pw_hash, role, created_at) "
                         "VALUES(1, 'gracz', 'h', 'user', 0)")
                .has_value());
    const auto game =
        std::stoll(f.text("SELECT DISTINCT game_id FROM rom_variants WHERE base_title = 'sf2'"));
    // MAME czeka na zgodę administratora: brak wersji → konflikt; po zgodzie uruchamiany jest zestaw gry.
    CHECK(resolve_game_runtime(f.db, 1, game).error().code == es::api::ErrorCode::conflict);
    REQUIRE(f.db.execute("INSERT INTO packages(id, kind) VALUES('emu:mame:stable', 'emulator')").has_value());
    REQUIRE(f.db.execute("INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
                         "VALUES('emu:mame:stable', zeroblob(32), 'current', 1)")
                .has_value());
    const auto rt = resolve_game_runtime(f.db, 1, game);
    INFO((rt ? "" : rt.error().detail));
    REQUIRE(rt.has_value());
    CHECK(std::to_string(rt->variant_id) == f.text("SELECT id FROM rom_variants WHERE name LIKE '% · sf2'"));
    CHECK(rt->launch_profile.set == "sf2");
    const auto slug = std::stoll(f.text("SELECT game_id FROM rom_variants WHERE base_title = 'mslug'"));
    CHECK(resolve_game_runtime(f.db, 1, slug)->launch_profile.entry == "sub/mslug.zip");  // nie BIOS

    // Kolejny skan niczego nie zmienia u klientów.
    const std::string rev = f.text("SELECT MAX(rev) FROM games");
    f.scan(3000);
    CHECK(f.text("SELECT MAX(rev) FROM games") == rev);
}

// Ręcznie: ES_ARCADE_XML=<rozpakowana lista MAME albo DAT FBNeo>.
TEST_CASE("6b-10c: prawdziwa lista z dysku", "[.real]") {
    const char* path = std::getenv("ES_ARCADE_XML");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(path != nullptr);
    const auto sets = read_arcade_xml(path);
    REQUIRE(sets.has_value());
    std::cout << sets->size() << " zestawow; sf2ua: " << sets->at("sf2ua").title << " <- "
              << sets->at("sf2ua").parent << '\n';
    for (const auto& dep : arcade_dependencies(*sets, "mslug")) {
        std::cout << "mslug <- " << dep << ", support " << sets->at(dep).support << '\n';
    }
}
