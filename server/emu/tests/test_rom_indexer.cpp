#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/rom_rules.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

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

TEST_CASE("6b-3: disc_of, merge_discs, playlist_entries, translations i HIDE_GROUPS", "[fast][server][emu]") {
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

    const auto pl = playlist_entries({"disc1.cue", "disc1.bin", "disc2.chd"});
    REQUIRE(pl.size() == 2);
    CHECK(pl[0] == "disc1.cue");
    CHECK(pl[1] == "disc2.chd");

    CHECK(base_title("Chrono Trigger (Japan) [T-En by Foo v1.1]") == "chrono trigger");
    CHECK(translation_lang("Chrono Trigger [T-En by Foo]") == "en");
    CHECK(is_translation_pool("[T-En]Collection"));
    CHECK(strip_pool_tag("Nintendo - Super Famicom [T-En] Collection") == "Nintendo - Super Famicom");

    const auto tags = detect_variant_tags("Game (USA) (Beta 2, Proto) [T-Pl]");
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::beta)) != 0U);
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::prototype)) != 0U);
    CHECK((tags & es::api::mask_bit(es::api::RomVariantTag::translation)) != 0U);
}

TEST_CASE("6b-3: RomIndexer rozpoznaje hardlinki NTFS po FileId i indeksuje przyrostowo",
          "[fast][server][emu]") {
    const fs::path dir = fs::temp_directory_path() / "es-rom-indexer-test";
    fs::remove_all(dir);
    fs::create_directories(dir / "mame");
    fs::create_directories(dir / "fbneo");
    const fs::path f1 = dir / "mame" / "mslug.zip";
    const fs::path f2 = dir / "fbneo" / "mslug.zip";
    std::ofstream(f1, std::ios::binary) << "arcade-rom-payload";
    REQUIRE(CreateHardLinkW(f2.c_str(), f1.c_str(), nullptr) != 0);

    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    REQUIRE(db->execute("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', 'test')").has_value());

    // Pierwszy skan: 2 ścieżki, 1 obiekt NTFS (hardlink hashowany raz).
    const auto s1 = index_rom_root(*db, 1, dir, 1000);
    INFO((s1 ? "" : s1.error()));
    REQUIRE(s1.has_value());
    CHECK(s1->paths_seen == 2);
    CHECK(s1->objects_hashed == 1);
    CHECK(s1->objects_reused == 1);
    auto paths =
        db->prepare("SELECT COUNT(*), COUNT(DISTINCT object_id) FROM root_file_paths WHERE root_id=1");
    REQUIRE(paths.has_value());
    REQUIRE(paths->step().value());
    CHECK(paths->column_int(0) == 2);
    CHECK(paths->column_int(1) == 1);
    REQUIRE(paths->reset().has_value());

    // Drugi skan bez zmian: 0 ponownych hashy.
    const auto s2 = index_rom_root(*db, 1, dir, 2000);
    REQUIRE(s2.has_value());
    CHECK(s2->paths_seen == 2);
    CHECK(s2->objects_hashed == 0);
    CHECK(s2->objects_reused == 2);

    // Review #3: usunięcie obu linków oznacza obiekt jako `missing`.
    fs::remove(f1);
    fs::remove(f2);
    const auto s3 = index_rom_root(*db, 1, dir, 3000);
    REQUIRE(s3.has_value());
    CHECK(s3->paths_seen == 0);
    auto st = db->query_text("SELECT state FROM file_objects LIMIT 1");
    REQUIRE(st.has_value());
    CHECK(*st == std::optional<std::string>("missing"));

    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("6b-3: index_rom_root uzywa unlocked i zapisuje last_scan_at", "[fast][server][emu]") {
    const fs::path dir = fs::temp_directory_path() / "es-rom-indexer-unlocked-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "nes");
    std::ofstream(dir / "nes" / "mario.nes", std::ios::binary) << "nes-rom-data";

    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    REQUIRE(db->execute("INSERT INTO library_roots(id, kind, path) VALUES(7, 'roms', 'test')").has_value());

    int unlocked_calls = 0;
    const auto stats = index_rom_root(*db, 7, dir, 5555, nullptr, [&](const std::function<void()>& fn) {
        ++unlocked_calls;
        fn();
    });
    REQUIRE(stats.has_value());
    CHECK(unlocked_calls >= 1);
    CHECK(stats->objects_hashed == 1);

    auto q = db->prepare("SELECT last_scan_at FROM library_roots WHERE id = 7");
    REQUIRE(q.has_value());
    REQUIRE(q->step().value());
    CHECK(q->column_int(0) == 5555);

    fs::remove_all(dir, ec);
}
