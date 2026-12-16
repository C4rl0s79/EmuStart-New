#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace es::srv::emu;
namespace fs = std::filesystem;

TEST_CASE("6b-6: list_runtime_packages, user_prefs, variant_choice i resolve_game_runtime",
          "[fast][server][emu]") {
    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    const auto emus = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), *systems);
    REQUIRE(emus.has_value());
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());

    // Użytkownik, gra emulowana i 2 warianty.
    REQUIRE(db->execute("INSERT INTO users(id, login, pw_hash, role, created_at) "
                        "VALUES(1, 'usr1', 'h', 'user', 100)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) "
                        "VALUES(10, 'emu', 'nes', 'Mario', 'mario', 1, 100)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_variants(id, game_id, system_id, name) "
                        "VALUES(101, 10, 'nes', 'Mario (Europe)'), (102, 10, 'nes', 'Mario (USA)')")
                .has_value());

    // Pakiety runtime: kolejność bios_set -> emulator -> emu_core.
    REQUIRE(db->execute("INSERT INTO packages(id, kind) VALUES "
                        "('core:nestopia', 'emu_core'), ('emu:retroarch', 'emulator'), "
                        "('bios:amiga', 'bios_set')")
                .has_value());
    auto ins_v = db->prepare(
        "INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
        "VALUES(?1, ?2, 'current', 1)");
    REQUIRE(ins_v.has_value());
    char tag = 1;
    for (const char* pid : {"core:nestopia", "emu:retroarch", "bios:amiga"}) {
        std::string h(32, tag++);
        REQUIRE(ins_v->reset().has_value());
        REQUIRE(ins_v->bind_text(1, pid).has_value());
        REQUIRE(ins_v->bind_blob(2, std::as_bytes(std::span(h))).has_value());
        REQUIRE(ins_v->step().has_value());
    }
    const auto pkgs = list_runtime_packages(*db);
    REQUIRE(pkgs.has_value());
    REQUIRE(pkgs->size() == 3);
    CHECK((*pkgs)[0].kind == es::api::PackageKind::bios_set);
    CHECK((*pkgs)[1].kind == es::api::PackageKind::emulator);
    CHECK((*pkgs)[2].kind == es::api::PackageKind::emu_core);

    // Preferencje konta.
    const auto def_prefs = get_user_emu_prefs(*db, 1);
    REQUIRE(def_prefs.has_value());
    REQUIRE(def_prefs->rom_regions.size() == 4);
    CHECK(def_prefs->rom_regions[0] == "Europe");

    UserEmuPrefs custom;
    custom.rom_regions = {"USA", "Europe"};
    custom.prefer_translation = true;
    REQUIRE(put_user_emu_prefs(*db, 1, custom).has_value());
    const auto got_prefs = get_user_emu_prefs(*db, 1);
    REQUIRE(got_prefs.has_value());
    CHECK(got_prefs->prefer_translation);
    CHECK(got_prefs->rom_regions[0] == "USA");

    // Wybór wariantu i resolve_game_runtime.
    const auto rt_def = resolve_game_runtime(*db, 1, 10);
    REQUIRE(rt_def.has_value());
    CHECK(rt_def->variant_id == 101);
    CHECK(rt_def->rom_package_id == "rom:101");
    CHECK(rt_def->emulator_choice == "core:nestopia");

    REQUIRE(set_game_variant_choice(*db, 1, 10, 102).has_value());
    const auto rt_acc = resolve_game_runtime(*db, 1, 10);
    REQUIRE(rt_acc.has_value());
    CHECK(rt_acc->variant_id == 102);
    CHECK(rt_acc->choice_source == es::api::VariantChoiceSource::account);
}
