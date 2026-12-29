#include "es/common/path.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/rom_rules.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/infra/library_root_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace es::srv::emu;
namespace fs = std::filesystem;

TEST_CASE("6b-3: match_folder na prawdziwych nazwach z Z:/ROMS i whd_title", "[fast][server][emu]") {
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());

    CHECK(match_folder(*systems, "Nintendo - GameCube - NKit RVZ [zstd-19-128k]") == "gamecube");
    CHECK(match_folder(*systems, "Sega - Mega CD & Sega CD") == "segacd");
    CHECK(match_folder(*systems, "Sony - PlayStation Portable (PSN) (Decrypted)") == "psp");
    CHECK(match_folder(*systems, "Atari - 8-bit Family (Retool)") == "atari800");
    CHECK(match_folder(*systems, "WHDLoad Games") == "amigawhdgames");
    CHECK(match_folder(*systems, "Microsoft - Xbox 360") == "xbox360");
    CHECK(match_folder(*systems, "Epoch - Game Pocket Computer") == "gamepock");

    const auto [t, tags] = whd_title("1869_v1.0_De_AGA_1653");
    CHECK(t == "1869");
    CHECK(tags == "(v1.0) (De) (AGA)");
}

TEST_CASE("6b-3: disc_of, merge_discs, translations i HIDE_GROUPS", "[fast][server][emu]") {
    const auto d = disc_of("Final Fantasy VII (USA) (Disc 2) (Rev 1)");
    REQUIRE(d.has_value());
    CHECK(d->prefix == "Final Fantasy VII (USA)");
    CHECK(d->index == 2);
    CHECK(d->tail == "(Rev 1)");

    const auto merged = merge_discs({{"ff7 (USA) (Disc 2).chd", {"ff7 (USA) (Disc 2).chd"}},
                                     {"ff7 (USA) (Disc 1).chd", {"ff7 (USA) (Disc 1).chd"}}},
                                    "psx");
    REQUIRE(merged.size() == 1);
    CHECK(merged[0].multidisc);
    CHECK(merged[0].rel == "ff7 (USA) (Disc 1).chd");
    CHECK(merged[0].files.size() == 2);

    CHECK(base_title("Chrono Trigger (Japan) [T-En by Foo v1.1]") == "chrono trigger");
    CHECK(translation_lang("Chrono Trigger [T-En by Foo]") == "en");
    CHECK(is_translation_pool("[T-En]Collection"));
    CHECK(strip_pool_tag("Nintendo - Super Famicom [T-En] Collection") == "Nintendo - Super Famicom");

    CHECK(detect_variant_tags("Zagle Demo Disc - May 2002 (USA)") ==
          es::api::mask_bit(es::api::RomVariantTag::demo));
    CHECK(detect_variant_tags("Democracy Discovery (USA)") == 0U);
    CHECK(is_reissue("Game (Europe) (Budget)"));
    CHECK(is_reissue("Game (Japan) (PlayStation the Best)"));
    CHECK_FALSE(is_reissue("The Best Budget Hits (USA)"));
    const auto tags = detect_variant_tags("Game (USA) (Beta 2, Proto) [T-Pl]");
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::beta)) != 0U);
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::prototype)) != 0U);
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::translation)) != 0U);
}

namespace {

struct Tree {
    fs::path dir;
    explicit Tree(const char* name) : dir(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~Tree() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;
    void file(const std::string& rel, const std::string& body = "x") const {
        const fs::path p = dir / es::common::path_of(rel);
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << body;
    }
};

es::db::Database fresh_db() {
    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    return std::move(*db);
}

SystemsCatalog catalog() {
    auto s = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(s.has_value());
    return std::move(*s);
}

std::int64_t count(es::db::Database& db, es::db::Sql sql) {
    auto st = db.prepare(sql);
    REQUIRE(st.has_value());
    REQUIRE(st->step().value());
    return st->column_int(0);
}

}  // namespace

TEST_CASE("6b-5: szybki skan - hardlink jednym obiektem, bez czytania plikow i bez sum",
          "[fast][server][emu]") {
    const Tree t("es-rom-scan-hardlink");
    t.file("mame/mslug.zip", "arcade-rom-payload");
    t.file("fbneo/x.zip", "x");
    fs::remove(t.dir / "fbneo" / "x.zip");
    REQUIRE(CreateHardLinkW((t.dir / "fbneo" / "mslug.zip").c_str(), (t.dir / "mame" / "mslug.zip").c_str(),
                            nullptr) != 0);
    auto db = fresh_db();
    const auto systems = catalog();
    {
        auto ins = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
        REQUIRE(ins.has_value());
        REQUIRE(ins->bind_text(1, es::common::utf8_of(t.dir)).has_value());
        REQUIRE(ins->step().has_value());
    }

    int unlocked = 0;
    const auto s1 = scan_rom_root(db, 1, t.dir, systems, 1000, {}, [&](const std::function<void()>& fn) {
        ++unlocked;
        fn();
    });
    INFO((s1 ? "" : s1.error()));
    REQUIRE(s1.has_value());
    CHECK(unlocked >= 1);
    CHECK(s1->paths_seen == 2);
    CHECK(s1->objects_new == 1);
    CHECK(s1->objects_reused == 1);
    CHECK(count(db, "SELECT COUNT(DISTINCT object_id) FROM root_file_paths WHERE root_id=1") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM file_objects WHERE sha256 IS NULL AND state = 'changed'") == 1);
    CHECK(count(db, "SELECT last_scan_at FROM library_roots WHERE id=1") == 1000);
    // mame i fbneo to dwie gry (różne systemy), ten sam plik
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE source='emu' AND deleted=0") == 2);

    CHECK(count(db, "SELECT COUNT(*) FROM file_objects WHERE sha256 IS NOT NULL") == 0);  // 6b-5: bez sum

    // Drugi skan bez zmian: nic nowego do policzenia.
    const auto s2 = scan_rom_root(db, 1, t.dir, systems, 2000);
    REQUIRE(s2.has_value());
    CHECK(s2->objects_new == 0);
    CHECK(s2->objects_changed == 0);
    CHECK(count(db, "SELECT COUNT(*) FROM file_objects WHERE state='changed'") == 1);

    // Zniknięcie plików: obiekt `missing`, gry zostają (8-98) do polecenia administratora.
    fs::remove(t.dir / "mame" / "mslug.zip");
    fs::remove(t.dir / "fbneo" / "mslug.zip");
    const auto s3 = scan_rom_root(db, 1, t.dir, systems, 3000);
    REQUIRE(s3.has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE source='emu' AND deleted=0") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM file_objects WHERE state='missing'") == 1);
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 4000, {}, {}, {}, true).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE source='emu' AND deleted=0") == 0);
}

TEST_CASE("7-7c: BIOS konsoli nie jest gra i znika z biblioteki po skanie", "[fast][server][emu]") {
    CHECK(is_bios_name("[BIOS] Sony PlayStation (USA)"));
    CHECK(is_bios_name("Sega CD (USA) (BIOS)"));
    CHECK_FALSE(is_bios_name("BioShock (USA)"));
    CHECK_FALSE(is_bios_name("Bios Fear (USA) (Demo)"));

    const Tree t("es-rom-scan-bios");
    t.file("gba/Gra (USA).gba");
    t.file("gba/[BIOS] Game Boy Advance (World).gba", "b");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    // Biblioteka sprzed zmiany: BIOS zapisany jako gra.
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    REQUIRE(db.execute("INSERT INTO games(id, source, system_id, title, sort_title, flags, rev, updated_at, "
                       "deleted) VALUES(500, 'emu', 'gba', 'BIOS', 'bios', 0, 0, 1000, 0)")
                .has_value());
    REQUIRE(
        db.execute("INSERT INTO rom_variants(game_id, system_id, name, base_title, tags, trans_lang, discs, "
                   "size, root_id, scan_key, seen_at, group_source, regions_json, languages_json) "
                   "VALUES(500, 'gba', '[BIOS] Game Boy Advance (World)', 'bios', 0, '', 1, 1, 1, "
                   "'gba/[bios] game boy advance (world).gba', 1000, 'title', '[]', '[]')")
            .has_value());

    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE id = 500 AND deleted = 1") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM change_log WHERE entity_id = 500 AND op = 'delete'") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM root_file_paths") == 2);  // plik nadal znany serwerowi
}

TEST_CASE("6b-4: gry jak w NXT - cue+bin, m3u, plyty bez m3u, gra-katalog, tlumaczenia, nieznane foldery",
          "[fast][server][emu]") {
    const Tree t("es-rom-scan-games");
    t.file("psx/Crash (USA).cue", "FILE \"Crash (USA).bin\" BINARY\r\n  TRACK 01 MODE2/2352\r\n");
    t.file("psx/Crash (USA).bin");
    t.file("psx/FF7 (USA) (Disc 1).chd");
    t.file("psx/FF7 (USA) (Disc 2).chd");
    t.file("psx/MGS (USA).m3u", "MGS (USA) (Disc 1).chd\nMGS (USA) (Disc 2).chd\n");
    t.file("psx/MGS (USA) (Disc 1).chd");
    t.file("psx/MGS (USA) (Disc 2).chd");
    t.file("psx/readme.txt");
    t.file("ps3/GAME1/PS3_GAME/PARAM.SFO");
    t.file("ps3/GAME1/PS3_GAME/USRDIR/EBOOT.BIN");
    t.file("snes/Chrono Trigger (USA).sfc");
    t.file(
        "[T-En]Collection/Nintendo - Super Famicom [T-En] Collection/Chrono Trigger (Japan) [T-En by X].sfc");
    t.file("Dziwny folder/a.bin");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());

    const auto s = scan_rom_root(db, 1, t.dir, systems, 1000);
    INFO((s ? "" : s.error()));
    REQUIRE(s.has_value());
    REQUIRE(s->unknown.size() == 1);
    CHECK(s->unknown[0] == "Dziwny folder");
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='psx'") == 3);
    CHECK(count(db, "SELECT discs FROM rom_variants WHERE name LIKE 'FF7%'") == 2);
    CHECK(count(db,
                "SELECT COUNT(*) FROM rom_files f JOIN rom_variants v ON v.id=f.variant_id "
                "WHERE v.name LIKE 'Crash%'") == 2);
    CHECK(count(db,
                "SELECT COUNT(*) FROM rom_files f JOIN rom_variants v ON v.id=f.variant_id "
                "WHERE v.name LIKE 'MGS%'") == 3);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='ps3'") == 1);
    CHECK(count(db,
                "SELECT COUNT(*) FROM rom_files f JOIN rom_variants v ON v.id=f.variant_id "
                "WHERE v.system_id='ps3'") == 2);
    // Tłumaczenie z kolekcji jest wersją tej samej gry co oryginał.
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='snes'") == 2);
    CHECK(count(db, "SELECT COUNT(DISTINCT game_id) FROM rom_variants WHERE system_id='snes'") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='snes' AND trans_lang='en'") == 1);

    CHECK(count(db, "SELECT COUNT(DISTINCT system_id) FROM rom_variants WHERE root_id = 1") == 3);

    // Drugi skan: te same wersje (id bez zmian), nic nie znika.
    const auto before = count(db, "SELECT SUM(id) FROM rom_variants");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000).has_value());
    CHECK(count(db, "SELECT SUM(id) FROM rom_variants") == before);
}

TEST_CASE("8-30: gry Xbox 360 ze sklepu maja tytul z pliku, same dodatki nie sa gra", "[fast][server][emu]") {
    const Tree t("es-rom-scan-x360");
    const auto package = [](std::u16string_view shop, std::u16string_view game) {
        std::string b(0x1800, '\0');
        b.replace(0, 4, "LIVE");
        for (const auto& [at, text] :
             {std::pair<std::size_t, std::u16string_view>{0x411, shop}, {0x1691, game}}) {
            for (std::size_t i = 0; i < text.size(); ++i) {
                b[at + 2 * i] = static_cast<char>(text[i] >> 8U);
                b[at + 2 * i + 1] = static_cast<char>(text[i] & 0xFFU);
            }
        }
        return b;
    };
    t.file("xbox360/58410001/000D0000/AAAA", package(u"Skrot", u"\u202EGra\u2122 vs. Test\n"));
    t.file("xbox360/58410001/00000002/0000", package(u"Dodatek", u"Dodatek"));
    t.file("xbox360/58410002/00080000/BBBB", package(u"Proba", u""));
    t.file("xbox360/58410003/000B0000/CCCC", package(u"Aktualizacja", u"Aktualizacja"));
    t.file("xbox360/58410004/000D0000/DDDD", "uszkodzony");
    t.file("xbox360/58410005/default.xex");
    t.file("xbox360/Gra vs. Test (USA).iso");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 5);
    CHECK(count(db,
                "SELECT COUNT(*) FROM rom_variants v JOIN games g ON g.id = v.game_id "
                "WHERE g.title = 'Gra vs. Test'") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE title = 'Proba' AND flags <> 0") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE title IN ('58410004', '58410005')") == 2);

    // Plik zajęty podczas następnego skanu: gra zostaje pod swoim tytułem.
    const HANDLE busy = CreateFileW((t.dir / "xbox360/58410002/00080000/BBBB").c_str(), GENERIC_READ, 0,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(busy != INVALID_HANDLE_VALUE);
    const auto again = scan_rom_root(db, 1, t.dir, systems, 2000);
    CloseHandle(busy);
    REQUIRE(again.has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE title = 'Proba' AND deleted = 0") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE title = '58410002'") == 0);
}

TEST_CASE("6b-18: korzen, ktory sam jest folderem systemu", "[fast][server][emu]") {
    const Tree t("es-rom-scan-root-system");
    t.file("WHDLoad/Games/1869_v1.0_AGA.lha", "a");
    t.file("WHDLoad/Games/1943_v1.4.lha", "b");
    t.file("WHDLoad/Demos/242_v1.2_Fairlight.lha", "c");
    t.file("snes/Zelda (USA).sfc", "d");
    t.file("snes/Hacki/Zelda X (USA).sfc", "e");
    auto db = fresh_db();
    const auto systems = catalog();
    const std::vector<std::string> roots{"WHDLoad/Games", "WHDLoad/Demos", "snes"};
    std::int64_t id = 0;
    for (const std::string& r : roots) {
        auto ins = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(?1, 'roms', ?2)");
        REQUIRE(ins.has_value());
        REQUIRE(ins->bind_int(1, ++id).has_value());
        REQUIRE(ins->bind_text(2, r).has_value());
        REQUIRE(ins->step().has_value());
        const auto s = scan_rom_root(db, id, t.dir / es::common::path_of(r), systems, 1000);
        INFO((s ? "" : s.error()));
        REQUIRE(s.has_value());
        CHECK(s->unknown.empty());
    }
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='amigawhdgames'") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='amigawhddemos'") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id='snes'") == 2);
    // Ścieżka w pakiecie bez uciętej pierwszej litery.
    CHECK(count(db, "SELECT COUNT(*) FROM rom_files WHERE pkg_path='1943_v1.4.lha'") == 1);
}

TEST_CASE("6b-13 R6-09: dowiazanie w korzeniu ROM nie wprowadza plikow spoza niego", "[fast][server][emu]") {
    const Tree secret("es-rom-scan-secret");
    secret.file("tajne.sfc", "dane serwera");
    const Tree t("es-rom-scan-junction");
    t.file("snes/Gra (USA).sfc", "x");
    const std::string cmd =
        "mklink /J \"" + (t.dir / "snes" / "link").string() + "\" \"" + secret.dir.string() + "\" >nul";
    REQUIRE(std::system(cmd.c_str()) == 0);  // NOLINT(cert-env33-c): test tworzy junction narzędziem systemu
    auto db = fresh_db();
    auto ins = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
    REQUIRE(ins->bind_text(1, es::common::utf8_of(t.dir)).has_value());
    REQUIRE(ins->step().has_value());
    const auto s = scan_rom_root(db, 1, t.dir, catalog(), 1000);
    REQUIRE(s.has_value());
    CHECK(s->paths_seen == 1);
    CHECK(s->skipped_reparse == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE source='emu' AND deleted=0") == 1);
    fs::remove(t.dir / "snes" / "link");
}

TEST_CASE("6b-4: ta sama sciezka i ten sam plik w drugim korzeniu licza sie raz", "[fast][server][emu]") {
    const Tree a("es-rom-scan-root-a");
    const Tree b("es-rom-scan-root-b");
    a.file("nes/Mario (USA).nes", "mario");
    b.file("nes/Zelda (USA).nes", "zelda");
    fs::create_directories(b.dir / "Nintendo - Nintendo Entertainment System");
    REQUIRE(CreateHardLinkW((b.dir / "Nintendo - Nintendo Entertainment System" / "Mario (USA).nes").c_str(),
                            (a.dir / "nes" / "Mario (USA).nes").c_str(), nullptr) != 0);
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'a'), (2, 'roms', 'b')")
                .has_value());
    const auto ra = scan_rom_root(db, 1, a.dir, systems, 1000);
    INFO((ra ? "" : ra.error()));
    REQUIRE(ra.has_value());
    const auto rb = scan_rom_root(db, 2, b.dir, systems, 1000);
    INFO((rb ? "" : rb.error()));
    REQUIRE(rb.has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE source='emu' AND deleted=0") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM file_objects") == 2);
}

TEST_CASE("6b-10a: regiony i jezyki z nazwy, klucz gry", "[fast][server][emu]") {
    using V = std::vector<std::string>;
    const auto a = name_locales("Gra (USA, Europe) (En,Fr,Pt-BR) (Rev 1)");
    CHECK(a.regions == V{"USA", "Europe"});
    CHECK(a.languages == V{"en", "fr", "pt-BR"});
    CHECK(name_locales("Gra (Hong Kong)").regions == V{"Hong Kong"});
    for (const char* none : {"Gra (USA, Beta)", "Gra (Disc 1)", "Gra", "Gra (", "Gra ()", "Gra (Encore)"}) {
        INFO(none);
        CHECK(name_locales(none).regions.empty());
        CHECK(name_locales(none).languages.empty());
    }
    CHECK(rom_game_ext_id("snes", "a") == "snes:ca978112ca1bbdca");
}

TEST_CASE("6b-10a: gra z ROM-u u klienta - migawka, delta, znikniecie i powrot", "[fast][server][emu]") {
    const Tree t("es-rom-scan-library");
    t.file("snes/Chrono Trigger (Japan).sfc");
    t.file("snes/Chrono Trigger (USA).sfc");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    es::srv::infra::LibraryStore library(db);
    const auto scan = [&](std::int64_t now) {
        REQUIRE(scan_rom_root(db, 1, t.dir, systems, now).has_value());
    };

    scan(1000);
    const auto first = library.snapshot(0, 10).value();
    REQUIRE(first.size() == 1);
    CHECK(first[0].key == "emu:" + rom_game_ext_id("snes", "chrono trigger"));
    CHECK(first[0].rev > 0);

    // Domyślna wersja konta: USA, World, Europe, Japan — wygrywa USA, choć Japan jest wcześniej w bazie.
    REQUIRE(db.execute("INSERT INTO systems(id, name) VALUES('snes', 'SNES') ON CONFLICT(id) DO NOTHING")
                .has_value());
    REQUIRE(
        db.execute(
              "INSERT INTO system_defaults(system_id, choice_key, priority) VALUES('snes', 'core:snes9x', 1)")
            .has_value());
    REQUIRE(db.execute("INSERT INTO packages(id, kind) VALUES('emu:retroarch:nightly', 'emulator'), "
                       "('core:snes9x:nightly', 'emu_core')")
                .has_value());
    REQUIRE(db.execute("INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
                       "SELECT id, randomblob(32), 'current', 1 FROM packages")
                .has_value());
    const auto rt = resolve_game_runtime(db, 1, first[0].id);
    const auto usa = count(db, "SELECT id FROM rom_variants WHERE name LIKE '%USA%'");
    REQUIRE(rt.has_value());
    CHECK(rt->variant_id == usa);

    const auto rev = library.server_rev().value();
    scan(2000);
    CHECK(library.server_rev().value() == rev);  // nic nowego dla klientów

    fs::remove_all(t.dir / "snes");
    scan(3000);
    CHECK(library.snapshot(0, 10).value().size() == 1);  // 8-98: brak pliku nie usuwa gry
    CHECK(library.server_rev().value() == rev);
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3100, {}, {}, {}, true).has_value());
    CHECK(library.snapshot(0, 10).value().empty());  // polecenie administratora
    auto delta = library.changes_since(rev, 10).value();
    REQUIRE(delta.size() == 1);
    CHECK(delta[0].key == first[0].key);
    CHECK_FALSE(delta[0].game.has_value());

    t.file("snes/Chrono Trigger (USA).sfc");
    scan(4000);
    const auto back = library.snapshot(0, 10).value();
    REQUIRE(back.size() == 1);
    CHECK(back[0].id == first[0].id);
    CHECK(back[0].key == first[0].key);

    // Baza sprzed 6b-10a: gra bez klucza dostaje go przy skanie, bez drugiego wiersza.
    REQUIRE(db.execute("DELETE FROM game_ext_ids").has_value());
    scan(5000);
    CHECK(library.snapshot(0, 10).value().at(0).key == first[0].key);
    CHECK(count(db, "SELECT COUNT(*) FROM games") == 1);
}

TEST_CASE("6b-20: oznaczenie dostaje tylko gra, ktorej wszystkie wersje je maja", "[fast][server][emu]") {
    const Tree t("es-rom-hide-flags");
    t.file("snes/Alfa (USA) (Demo).sfc");
    t.file("snes/Beta (USA) (Beta).sfc");
    t.file("snes/Beta (Europe).sfc");
    t.file("snes/Gamma (USA) (Hack).sfc");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'x')").has_value());
    const auto flags = [&](es::db::Sql sql) { return static_cast<std::uint32_t>(count(db, sql)); };
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    CHECK(flags("SELECT flags FROM games WHERE title = 'Alfa'") ==
          es::api::mask_bit(es::api::GameFlag::demo));
    CHECK(flags("SELECT flags FROM games WHERE title = 'Beta'") == 0U);
    CHECK(flags("SELECT flags FROM games WHERE title = 'Gamma'") ==
          es::api::mask_bit(es::api::GameFlag::pirate));
    const auto rev = count(db, "SELECT MAX(rev) FROM change_log");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000).has_value());
    CHECK(count(db, "SELECT MAX(rev) FROM change_log") == rev);  // bez zmian = bez wpisów dla klientów

    t.file("snes/Alfa (USA).sfc");  // doszła pełna wersja: gra wraca na listę
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3000).has_value());
    CHECK(flags("SELECT flags FROM games WHERE title = 'Alfa'") == 0U);
}

TEST_CASE("8-31: skan jednej platformy nie rusza pozostalych", "[fast][server][emu]") {
    const Tree t("es-rom-scan-one");
    t.file("gba/Stara (USA).gba");
    t.file("gba/Zostaje (USA).gba");
    t.file("nes/Zniknie (USA).nes");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    REQUIRE(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0") == 3);

    fs::remove(t.dir / "gba" / "Stara (USA).gba");
    fs::remove(t.dir / "nes" / "Zniknie (USA).nes");
    t.file("gba/Nowa (USA).gba");
    t.file("nes/Nowa NES (USA).nes");
    const auto one = scan_rom_root(db, 1, t.dir, systems, 2000, {}, {}, "gba", true);
    REQUIRE(one.has_value());
    CHECK(one->paths_seen == 2);  // tylko pliki GBA
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0 AND system_id = 'gba'") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0 AND title LIKE 'Stara%'") == 0);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0 AND title LIKE 'Zniknie%'") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE title LIKE 'Nowa NES%'") == 0);
    CHECK(count(db, "SELECT COUNT(*) FROM root_file_paths") == 3);
    CHECK(count(db, "SELECT last_scan_at FROM library_roots WHERE id = 1") == 1000);

    // Pełny skan z poleceniem administratora obejmuje wszystkie platformy.
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3000, {}, {}, {}, true).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0 AND title LIKE 'Zniknie%'") == 0);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0") == 3);
}

TEST_CASE("8-31: skan platformy po przeniesieniu folderu, wspolne pliki i nieczytelny folder",
          "[fast][server][emu]") {
    const Tree t("es-rom-scan-move");
    t.file("mame/mslug.zip");
    fs::create_directories(t.dir / "fbneo");
    fs::create_hard_link(t.dir / "mame" / "mslug.zip", t.dir / "fbneo" / "mslug.zip");
    t.file("gba/Gra (USA).gba", "g");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());

    // Plik wspólny: ścieżka w folderze drugiej platformy zostaje.
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000, {}, {}, "fbneo").has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM root_file_paths WHERE rel_path = 'mame/mslug.zip'") == 1);

    // 8-32: nowa wersja zmienia dane gry na liście klientów, skan bez zmian nie.
    const auto rev = [&] { return count(db, "SELECT rev FROM games WHERE system_id = 'gba'"); };
    const auto before = rev();
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2100).has_value());
    CHECK(rev() == before);
    t.file("gba/Gra (Japan).gba", "gg");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2200).has_value());
    CHECK(rev() > before);

    // Folder zniknął: skan platformy zapomina ścieżki, a gra i jej wersje zostają (8-98).
    fs::rename(t.dir / "gba", t.dir / "schowek");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3000, {}, {}, "gba").has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id = 'gba'") == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM root_file_paths WHERE rel_path LIKE 'gba/%'") == 0);

    // Folder zajęty na wyłączność nie jest pusty: gry i ścieżki zostają, w skanie platformy i pełnym.
    const HANDLE h = CreateFileW((t.dir / "mame").c_str(), FILE_LIST_DIRECTORY, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    const auto one = scan_rom_root(db, 1, t.dir, systems, 4000, {}, {}, "mame");
    const auto all = scan_rom_root(db, 1, t.dir, systems, 5000);
    CloseHandle(h);
    REQUIRE(one.has_value());
    REQUIRE(all.has_value());
    CHECK(one->unreadable == 1);
    CHECK(all->unreadable == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id = 'mame'") == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM root_file_paths WHERE rel_path = 'mame/mslug.zip'") == 1);
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 6000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE system_id = 'mame'") == 1);
}

TEST_CASE("8-98: pusty folder nie usuwa gier ani wyborow, powrot plikow przywraca", "[fast][server][emu]") {
    const Tree t("es-rom-scan-empty");
    t.file("snes/Gra (USA).sfc", "u");
    t.file("snes/Gra (Japan).sfc", "jj");
    t.file("snes/Inna (USA).sfc", "iii");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'C:/test')").has_value());
    REQUIRE(db.execute("INSERT INTO users(id, login, pw_hash, role, created_at) "
                       "VALUES(7, 'gracz', 'h', 'user', 1)")
                .has_value());
    const auto scan = [&](std::int64_t now) {
        REQUIRE(scan_rom_root(db, 1, t.dir, systems, now).has_value());
    };
    scan(1000);
    REQUIRE(db.execute("INSERT INTO user_variant_choice(user_id, game_id, variant_id) SELECT 7, game_id, id "
                       "FROM rom_variants WHERE name LIKE '%Japan%'")
                .has_value());
    const auto game = count(db, "SELECT game_id FROM rom_variants WHERE name LIKE '%Japan%'");
    const auto japan = count(db, "SELECT id FROM rom_variants WHERE name LIKE '%Japan%'");
    const auto missing = [&] {
        return es::srv::infra::LibraryRootStore(db).list().value().at(0).files_missing;
    };
    CHECK(missing() == 0);

    // Wersja bez pliku schodzi na koniec i nie jest już domyślna.
    REQUIRE(db.execute("DELETE FROM user_variant_choice").has_value());
    REQUIRE(list_game_variants(db, 7, game).value().items.front().id != japan);
    fs::remove(t.dir / "snes" / "Gra (USA).sfc");
    scan(2000);
    CHECK(missing() == 1);
    CHECK(list_game_variants(db, 7, game).value().items.front().id == japan);

    // Wybór konta zostaje, gdy cały folder zniknie.
    REQUIRE(db.execute("INSERT INTO user_variant_choice(user_id, game_id, variant_id) SELECT 7, game_id, id "
                       "FROM rom_variants WHERE name LIKE '%Japan%'")
                .has_value());
    const auto before = count(db, "SELECT COUNT(*) FROM rom_variants");
    fs::rename(t.dir / "snes", t.dir.parent_path() / "es-rom-scan-empty-obok");
    scan(3000);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == before);
    CHECK(count(db, "SELECT COUNT(*) FROM games WHERE deleted = 0") == 2);
    CHECK(count(db, "SELECT variant_id FROM user_variant_choice") == japan);
    CHECK(missing() == 3);

    fs::rename(t.dir.parent_path() / "es-rom-scan-empty-obok", t.dir / "snes");
    scan(4000);
    CHECK(count(db, "SELECT variant_id FROM user_variant_choice") == japan);
    CHECK(missing() == 1);
    CHECK(count(db, "SELECT COUNT(*) FROM file_objects WHERE state = 'missing'") == 1);  // reszta do pobrania

    // Zmiana nazwy pliku: ta sama gra, wybór idzie za plikiem.
    fs::rename(t.dir / "snes" / "Gra (Japan).sfc", t.dir / "snes" / "Gra (Japan) (En).sfc");
    scan(5000);
    CHECK(count(db,
                "SELECT COUNT(*) FROM rom_variants WHERE name LIKE '%Japan%' AND name NOT LIKE "
                "'%(En)%'") == 0);
    CHECK(count(db,
                "SELECT COUNT(*) FROM user_variant_choice c JOIN rom_variants v ON v.id = c.variant_id "
                "WHERE v.name LIKE '%(En)%'") == 1);
}

TEST_CASE("8-98: pusty folder platformy ze wspolnymi plikami nie traci wersji", "[fast][server][emu]") {
    const Tree t("es-rom-scan-shared");
    t.file("mame/mslug.zip");
    fs::create_directories(t.dir / "fbneo");
    fs::create_hard_link(t.dir / "mame" / "mslug.zip", t.dir / "fbneo" / "mslug.zip");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'C:/t')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    REQUIRE(count(db, "SELECT COUNT(*) FROM rom_variants") == 2);
    fs::remove(t.dir / "mame" / "mslug.zip");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 2);
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3000, {}, {}, {}, true).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 1);
}

TEST_CASE("8-98: gra bez pliku nie zaslania kopii z drugiego folderu", "[fast][server][emu]") {
    const Tree a("es-rom-scan-a");
    const Tree b("es-rom-scan-b");
    a.file("snes/Gra (USA).sfc", "u");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'C:/a'), "
                       "(2, 'roms', 'C:/b')")
                .has_value());
    REQUIRE(scan_rom_root(db, 1, a.dir, systems, 1000).has_value());
    fs::remove(a.dir / "snes" / "Gra (USA).sfc");
    b.file("snes/Gra (USA).sfc", "uu");
    REQUIRE(scan_rom_root(db, 1, a.dir, systems, 2000).has_value());
    REQUIRE(scan_rom_root(db, 2, b.dir, systems, 2000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants") == 1);
    CHECK(count(db, "SELECT root_id FROM rom_variants") == 2);
}

TEST_CASE("8-98: nieczytelny podfolder nie ucina spisu plikow gry", "[fast][server][emu]") {
    const Tree t("es-rom-scan-partial");
    t.file("ps3/Gra.ps3/PS3_GAME/PARAM.SFO", "a");
    t.file("ps3/Gra.ps3/PS3_GAME/USRDIR/EBOOT.BIN", "bb");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'C:/t')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    REQUIRE(count(db, "SELECT COUNT(*) FROM rom_files") == 2);
    const HANDLE h =
        CreateFileW((t.dir / "ps3" / "Gra.ps3" / "PS3_GAME" / "USRDIR").c_str(), FILE_LIST_DIRECTORY, 0,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    const auto r = scan_rom_root(db, 1, t.dir, systems, 2000);
    CloseHandle(h);
    REQUIRE(r.has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM rom_files") == 2);
}

TEST_CASE("8-110: skan bez zmian nie zapisuje gier, a zmiana jednej dotyczy tylko jej",
          "[fast][server][emu]") {
    const Tree t("es-rom-scan-same");
    t.file("snes/Gra (USA).sfc", "u");
    t.file("snes/Inna (Europe) (En,Fr).sfc", "ii");
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'C:/test')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    REQUIRE(db.execute("CREATE TABLE writes(what TEXT)").has_value());
    REQUIRE(
        db.execute("CREATE TRIGGER w1 AFTER DELETE ON rom_files BEGIN INSERT INTO writes VALUES('f'); END")
            .has_value());
    REQUIRE(
        db.execute("CREATE TRIGGER w2 AFTER INSERT ON rom_files BEGIN INSERT INTO writes VALUES('f'); END")
            .has_value());
    REQUIRE(db.execute("CREATE TRIGGER w3 AFTER UPDATE ON games BEGIN INSERT INTO writes VALUES('g'); END")
                .has_value());
    REQUIRE(db.execute("CREATE TRIGGER w4 AFTER UPDATE OF name ON rom_variants BEGIN INSERT INTO writes "
                       "VALUES('v'); END")
                .has_value());
    const auto again = scan_rom_root(db, 1, t.dir, systems, 2000);
    REQUIRE(again.has_value());
    CHECK(again->variants == 2);
    CHECK(count(db, "SELECT COUNT(*) FROM writes") == 0);
    CHECK(count(db, "SELECT COUNT(*) FROM rom_variants WHERE seen_at = 2000") == 2);

    t.file("snes/Gra (USA).sfc", "dluzsza");
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 3000).has_value());
    CHECK(count(db, "SELECT COUNT(*) FROM writes WHERE what = 'v'") == 1);
    CHECK(count(db, "SELECT size FROM rom_variants WHERE name LIKE 'Gra%'") == 7);
}

// 8-50: zapytanie w złej kolejności przeglądało przy każdej grze całą platformę (18 s, teraz ok. 1 s).
TEST_CASE("Budzet: ponowny skan 20 tys. plikow jednej platformy", "[budget]") {
    const Tree t("es-rom-scan-budget");
    for (int i = 0; i < 20'000; ++i) {
        t.file("snes/Gra numer " + std::to_string(i) + " (USA).sfc");
    }
    auto db = fresh_db();
    const auto systems = catalog();
    REQUIRE(db.execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 1000).has_value());
    CHECK(known_files(db, 1, "") == 20'000);
    CHECK(known_files(db, 1, "snes") == 20'000);
    CHECK(known_files(db, 1, "nes") == 0);
    const auto start = GetTickCount64();
    REQUIRE(scan_rom_root(db, 1, t.dir, systems, 2000).has_value());
    CHECK(GetTickCount64() - start < 10'000);
}
