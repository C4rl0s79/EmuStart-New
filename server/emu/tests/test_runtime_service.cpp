#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/core_catalog.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>

using namespace es::srv::emu;
namespace fs = std::filesystem;

TEST_CASE("Libretro: wspolny katalog SQL, pobranie na wybor", "[fast][server][emu][libretro]") {
    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    const auto emus = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), *systems);
    REQUIRE(emus.has_value());
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());
    REQUIRE(
        db->execute("INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1,'usr1','h','user',1)")
            .has_value());
    REQUIRE(db->execute("INSERT INTO games(id,source,system_id,title,sort_title,rev,updated_at) VALUES "
                        "(10,'emu','snes','A','a',1,1),(11,'emu','snesmsu1','B','b',1,1),"
                        "(12,'emu','nes','C','c',1,1)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_variants(id,game_id,system_id,name) VALUES (10,10,'snes','A')")
                .has_value());
    CoreSnapshot snapshot;
    const std::string info =
        "# categories = Player\r\ncategories = \"Emulator\" # comment\r\n"
        "supported_extensions = \"sfc|smc|nes\"\n"
        "database = \"Nintendo - Super Nintendo Entertainment System|Nintendo - Nintendo Entertainment "
        "System\"\n"
        "display_name = \"Test\"\n";
    for (int i = 0; i < 20; ++i) {
        const auto name = "newcore" + std::to_string(i);
        snapshot.info[name] = info;
        snapshot.binaries.insert(name);
    }
    snapshot.info["snes9x"] = info;
    snapshot.binaries.insert("snes9x");
    snapshot.info["rpcs3"] =
        "categories = Emulator\ncorename = RPCS3\nsupported_extensions = iso|bin\n"
        "database = Sony - PlayStation 3\n";
    snapshot.binaries.insert("rpcs3");
    snapshot.info["bsnes"] =
        "categories = Emulator\nsystemid = super_nes\ncorename = bsnes\n"
        "supported_extensions = smc|sfc|swc|fig|gb|gbc|bs\n"
        "database = Nintendo - Super Nintendo Entertainment System|Nintendo - Sufami Turbo|Nintendo - "
        "Satellaview\n";
    snapshot.binaries.insert("bsnes");
    snapshot.info["absent"] = info;
    snapshot.info["tool"] = "categories = Tool\n" + info;
    snapshot.binaries.insert("tool");
    snapshot.info["bad"] = "categories = \"broken\n" + info;
    snapshot.binaries.insert("bad");
    REQUIRE(publish_core_snapshot(*db, *systems, *emus, snapshot).has_value());
    // Nowe wersje wchodzą same, także FBNeo i MAME (decyzja 2026-12-28).
    for (const char* name : {"snes9x", "newcore0", "fbneo", "mame2010"}) {
        CHECK(core_policy(*emus, name) == es::api::UpdatePolicy::auto_);
    }
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());
    const auto all = list_system_emulators(*db, 1);
    REQUIRE(all.has_value());
    CHECK(es::api::parse_system_emulator_list(es::api::to_json(*all)) == *all);
    const auto options = [&](std::string_view system) {
        auto it = std::ranges::find_if(all->items, [&](const auto& x) { return x.system_id == system; });
        REQUIRE(it != all->items.end());
        return it->options;
    };
    auto snes = options("snes");
    CHECK(snes.size() == 22);
    CHECK(std::ranges::any_of(snes, [](const auto& o) { return o.choice.core == "bsnes"; }));
    CHECK(db->query_text("SELECT systems_json FROM cores WHERE name='bsnes'").value().value() ==
          R"(["satellaview","snes"])");
    CHECK(options("snesmsu1").size() == 1);
    CHECK(options("nes").size() >= 20);
    REQUIRE(!snes.empty());
    auto choice = snes.back().choice;
    REQUIRE(choice.core.has_value());
    const auto scheduled = [&] {
        auto items = needed_items(*db, *emus);
        REQUIRE(items.has_value());
        return std::ranges::contains(*items, *choice.core, &NeededItem::core);
    };
    CHECK_FALSE(scheduled());
    REQUIRE(set_game_emulator_choice(*db, 1, 10, choice).has_value());
    CHECK(scheduled());
    REQUIRE(db->execute("INSERT INTO file_objects(id, size, state) VALUES (10, 1, 'changed')").has_value());
    REQUIRE(db->execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) VALUES(10,'A.sfc',10)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO packages(id,kind) VALUES "
                        "('emu:retroarch:nightly','emulator'), ('core:snes9x:nightly','emu_core')")
                .has_value());
    REQUIRE(db->execute("INSERT INTO package_versions(package_id,index_sha256,state,created_at) "
                        "SELECT id,randomblob(32),'current',1 FROM packages")
                .has_value());
    auto wanted =
        db->prepare("INSERT INTO jobs(kind,target,state) VALUES('emu_check','want:' || ?1,'queued')");
    REQUIRE((wanted && wanted->bind_text(1, *choice.core) && wanted->step()));
    const auto waiting = resolve_game_runtime(*db, 1, 10);
    REQUIRE_FALSE(waiting);
    CHECK(waiting.error().detail.contains("serwer przygotowuje"));
    auto package =
        db->prepare("INSERT INTO packages(id,kind) VALUES('core:' || ?1 || ':nightly','emu_core')");
    REQUIRE((package && package->bind_text(1, *choice.core) && package->step()));
    REQUIRE(db->execute("INSERT INTO package_versions(package_id,index_sha256,state,created_at) "
                        "SELECT id,randomblob(32),'current',1 FROM packages WHERE id LIKE 'core:newcore%'")
                .has_value());
    const auto selected = resolve_game_runtime(*db, 1, 10);
    REQUIRE(selected.has_value());
    CHECK(selected->core == "core:" + *choice.core + ":nightly");
    CHECK(selected->options.size() == snes.size());
    // Opis rdzenia bez rozszerzenia pliku gry nie odbiera wyboru.
    REQUIRE(db->execute("UPDATE rom_files SET pkg_path = 'A.fig' WHERE variant_id = 10").has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->options.size() == snes.size());
    REQUIRE(db->execute("UPDATE rom_files SET pkg_path = 'A.sfc' WHERE variant_id = 10").has_value());
    CHECK(selected->choice_source == es::api::RuntimeChoiceSource::game);
    CHECK_FALSE(publish_core_snapshot(*db, *systems, *emus, {}).has_value());
    CHECK(scheduled());
    snapshot.binaries.erase(*choice.core);
    REQUIRE(publish_core_snapshot(*db, *systems, *emus, snapshot).has_value());
    CHECK_FALSE(scheduled());
    // Świeży rdzeń o wcześniejszej nazwie nie wchodzi przed dotychczasowe.
    snapshot.info["aaa"] = info;
    snapshot.binaries.insert("aaa");
    REQUIRE(publish_core_snapshot(*db, *systems, *emus, snapshot).has_value());
    CHECK(db->query_text(
                "SELECT choice_key FROM system_defaults WHERE system_id = 'snes' ORDER BY priority DESC "
                "LIMIT 1")
              .value() == "core:aaa");
    // Konsola z własnym emulatorem ma do wyboru także rdzenie, ale domyślny zostaje emulator.
    CHECK(db->query_text("SELECT group_concat(choice_key) FROM (SELECT choice_key FROM system_defaults WHERE "
                         "system_id = 'ps3' ORDER BY priority)")
              .value() == "emu:rpcs3,core:rpcs3");
    const auto fallback = resolve_game_runtime(*db, 1, 10);
    REQUIRE(fallback.has_value());
    CHECK(fallback->core == "core:snes9x:nightly");
    snapshot.binaries.insert(*choice.core);
    REQUIRE(publish_core_snapshot(*db, *systems, *emus, snapshot).has_value());
    CHECK(scheduled());
    CHECK(resolve_game_runtime(*db, 1, 10)->core == selected->core);
}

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

    REQUIRE(db->execute("INSERT INTO file_objects(id, vol_serial, file_id, size, mtime_ns, state) "
                        "VALUES(1, 1, x'00000000000000000000000000000000', 1, 1, 'changed')")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) "
                        "VALUES(101, 'Mario.nes', 1), (102, 'Mario (USA).nes', 1)")
                .has_value());

    // Pakiety runtime: kolejność bios_set -> emulator -> emu_core.
    REQUIRE(db->execute("INSERT INTO packages(id, kind) VALUES "
                        "('core:nestopia:nightly', 'emu_core'), ('emu:retroarch:nightly', 'emulator'), "
                        "('bios:amiga', 'bios_set')")
                .has_value());
    auto ins_v = db->prepare(
        "INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
        "VALUES(?1, ?2, 'current', 1)");
    REQUIRE(ins_v.has_value());
    char tag = 1;
    for (const char* pid : {"core:nestopia:nightly", "emu:retroarch:nightly", "bios:amiga"}) {
        std::string h(32, tag++);
        REQUIRE(ins_v->reset().has_value());
        REQUIRE(ins_v->bind_text(1, pid).has_value());
        REQUIRE(ins_v->bind_blob(2, std::as_bytes(std::span(h))).has_value());
        REQUIRE(ins_v->step().has_value());
    }
    const auto pkgs = list_runtime_packages(*db);
    REQUIRE(pkgs.has_value());
    REQUIRE(pkgs->items.size() == 3);
    CHECK(pkgs->items[0].kind == es::api::PackageKind::bios_set);
    CHECK(pkgs->items[1].kind == es::api::PackageKind::emulator);
    CHECK(pkgs->items[2].kind == es::api::PackageKind::emu_core);
    CHECK(pkgs->items[2].games == 1);
    CHECK(pkgs->items[1].systems.size() > 40);  // RetroArch: systemy wszystkich rdzeni

    // Preferencje konta.
    const auto def_prefs = get_user_emu_prefs(*db, 1);
    REQUIRE(def_prefs.has_value());
    CHECK(def_prefs->rom_regions == std::vector<std::string>{"USA", "World", "Europe", "Japan"});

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
    CHECK(rt_def->rom == "rom:101");
    CHECK(rt_def->emulator == "emu:retroarch:nightly");
    CHECK(rt_def->core == "core:nestopia:nightly");
    CHECK(rt_def->bios == std::vector<std::string>{"bios:amiga"});
    // Pliki systemowe innego emulatora samodzielnego nie idą z tą grą (8-34).
    REQUIRE(db->execute("INSERT INTO packages(id, kind) VALUES ('bios:xemu', 'bios_set')").has_value());
    std::string xemu_hash(32, 'x');
    REQUIRE(ins_v->reset().has_value());
    REQUIRE(ins_v->bind_text(1, "bios:xemu").has_value());
    REQUIRE(ins_v->bind_blob(2, std::as_bytes(std::span(xemu_hash))).has_value());
    REQUIRE(ins_v->step().has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->bios == std::vector<std::string>{"bios:amiga"});
    CHECK(rt_def->launch_profile.entry == "Mario.nes");
    CHECK(rt_def->launch_profile.save_key.starts_with("nes_"));
    CHECK(rt_def->launch_profile.save_key.size() == 20);
    CHECK(std::ranges::find(rt_def->launch_profile.exts, "nes") != rt_def->launch_profile.exts.end());
    CHECK(std::ranges::find(rt_def->launch_profile.exts, "zip") == rt_def->launch_profile.exts.end());
    CHECK_FALSE(rt_def->launch_profile.set.has_value());
    REQUIRE(rt_def->options.size() == 1);  // fceumm nie ma wersji na serwerze
    CHECK(rt_def->options[0].display == "RetroArch: Nestopia UE");
    CHECK(resolve_game_runtime(*db, 1, 10, 999).error().code == es::api::ErrorCode::validation_failed);

    // 8-30: gra ze sklepu Xbox 360, nie dodatek leżący przed nią.
    REQUIRE(db->execute("UPDATE rom_files SET pkg_path = '58410001/000D0000/AAAA' WHERE variant_id = 101")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) SELECT variant_id, "
                        "'58410001/00000002/0000', object_id FROM rom_files "
                        "WHERE variant_id = 101")
                .has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->launch_profile.entry == "58410001/000D0000/AAAA");
    REQUIRE(db->execute("UPDATE rom_files SET pkg_path = '58410001/gra.xex' WHERE pkg_path LIKE '%AAAA'")
                .has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->launch_profile.entry == "58410001/gra.xex");

    // Wybór emulatora: gra > system > domyślny; wybrany bez wersji na serwerze → konflikt, bez zamiany.
    using es::api::EmulatorChoice;
    using es::api::ReleaseChannel;
    using es::api::RuntimeChoiceSource;
    const EmulatorChoice nestopia{"retroarch", "nestopia", ReleaseChannel::nightly};
    const EmulatorChoice fceumm{"retroarch", "fceumm", ReleaseChannel::nightly};
    CHECK(set_game_emulator_choice(*db, 1, 10, fceumm).error().code == es::api::ErrorCode::validation_failed);
    CHECK(set_system_emulator_choice(*db, 1, "brak", nestopia).error().code == es::api::ErrorCode::not_found);
    REQUIRE(set_system_emulator_choice(*db, 1, "nes", nestopia).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->choice_source == RuntimeChoiceSource::system);
    REQUIRE(set_game_emulator_choice(*db, 1, 10, nestopia).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->choice_source == RuntimeChoiceSource::game);
    REQUIRE(db->execute("UPDATE user_game_choice SET choice_key = 'core:fceumm'").has_value());
    CHECK(resolve_game_runtime(*db, 1, 10).error().code == es::api::ErrorCode::conflict);
    REQUIRE(set_game_emulator_choice(*db, 1, 10, std::nullopt).has_value());
    REQUIRE(set_system_emulator_choice(*db, 1, "nes", std::nullopt).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->choice_source == RuntimeChoiceSource::default_);

    // Domyślny z panelu (8-31): niepobrany nie blokuje gry, wybór gracza jest ważniejszy, null wraca do
    // katalogu.
    CHECK(set_default_emulator(*db, "nes", fceumm).error().code == es::api::ErrorCode::validation_failed);
    REQUIRE(db->execute("INSERT INTO system_defaults(system_id, choice_key, priority) "
                        "VALUES('nes', 'core:snes9x', 99)")
                .has_value());
    const auto all = list_system_emulators(*db, std::nullopt);
    REQUIRE(all.has_value());
    REQUIRE(all->items.at(0).options.size() > 1);
    CHECK_FALSE(all->items[0].choice.has_value());
    const auto other =
        std::ranges::find_if(all->items[0].options, [&](const auto& o) { return o.choice != nestopia; });
    REQUIRE(other != all->items[0].options.end());
    REQUIRE(set_default_emulator(*db, "nes", other->choice).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->core == "core:nestopia:nightly");
    CHECK(resolve_game_runtime(*db, 1, 10)->choice_source == RuntimeChoiceSource::default_);
    const auto panel = list_system_emulators(*db, std::nullopt);
    REQUIRE(panel.has_value());
    REQUIRE(panel->items.size() == 1);
    CHECK(panel->items[0].system_id == "nes");
    CHECK(panel->items[0].choice == other->choice);
    REQUIRE(set_system_emulator_choice(*db, 1, "nes", nestopia).has_value());
    const auto mine = list_system_emulators(*db, 1);
    REQUIRE(mine.has_value());
    CHECK(mine->items.at(0).choice == nestopia);
    CHECK_FALSE(list_system_emulators(*db, 2)->items.at(0).choice.has_value());  // inny gracz: bez wyboru
    CHECK(std::ranges::none_of(mine->items[0].options,
                               [&](const auto& o) { return o.choice == other->choice; }));
    CHECK(es::api::parse_system_emulator_list(es::api::to_json(*mine)) == *mine);
    REQUIRE(set_system_emulator_choice(*db, 1, "nes", std::nullopt).has_value());
    REQUIRE(set_default_emulator(*db, "nes", std::nullopt).has_value());
    CHECK(set_default_emulator(*db, "brak", nestopia).error().code == es::api::ErrorCode::not_found);

    REQUIRE(set_game_variant_choice(*db, 1, 10, 102).has_value());
    const auto rt_acc = resolve_game_runtime(*db, 1, 10);
    REQUIRE(rt_acc.has_value());
    CHECK(rt_acc->variant_id == 102);
    CHECK(rt_acc->variant_source == es::api::VariantChoiceSource::account);

    // Wyczyszczenie wyboru wariantu wraca do domyślnego; brak gry odrzucany.
    REQUIRE(set_game_variant_choice(*db, 1, 10, std::nullopt).has_value());
    CHECK_FALSE(set_game_variant_choice(*db, 1, 9999, std::nullopt).has_value());
    const auto rt_cleared = resolve_game_runtime(*db, 1, 10);
    REQUIRE(rt_cleared.has_value());
    CHECK(rt_cleared->variant_id == 101);
    CHECK(rt_cleared->variant_source == es::api::VariantChoiceSource::default_);

    // Puste tablice w user_prefs nie są nadpisywane domyślnymi.
    UserEmuPrefs empty_prefs;
    empty_prefs.rom_regions.clear();
    empty_prefs.rom_languages.clear();
    empty_prefs.show_hidden_variants = true;
    REQUIRE(put_user_emu_prefs(*db, 1, empty_prefs).has_value());
    const auto got_empty = get_user_emu_prefs(*db, 1);
    REQUIRE(got_empty.has_value());
    CHECK(got_empty->rom_regions.empty());
    CHECK(got_empty->rom_languages.empty());
    CHECK(got_empty->show_hidden_variants);

    // Ukryte warianty i prefers_translation.
    auto hidden = db->prepare(
        "INSERT INTO rom_variants(id, game_id, system_id, name, tags, regions_json, languages_json, "
        "trans_lang) "
        "VALUES(103, 10, 'nes', 'Mario [T-Pl]', ?1, '[\"Japan\"]', '[\"pl\"]', 'pl')");
    REQUIRE(hidden.has_value());
    REQUIRE(hidden
                ->bind_int(1, es::api::mask_bit(es::api::RomVariantTag::beta) |
                                  es::api::mask_bit(es::api::RomVariantTag::translation))
                .has_value());
    REQUIRE(hidden->step().has_value());
    REQUIRE(db->execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) VALUES(103, 'pl.nes', 1)")
                .has_value());
    empty_prefs.show_hidden_variants = false;
    empty_prefs.prefer_translation = true;
    REQUIRE(put_user_emu_prefs(*db, 1, empty_prefs).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->variant_id == 101);  // ukryty pomijany bez show_hidden_variants
    CHECK(list_game_variants(*db, 1, 10)->items.size() == 2);
    REQUIRE(set_game_variant_choice(*db, 1, 10, 103).has_value());  // wybrany ukryty jest na liście
    const auto with_chosen = list_game_variants(*db, 1, 10);
    REQUIRE(with_chosen->items.size() == 3);
    CHECK(with_chosen->chosen == 103);
    CHECK(with_chosen->items[0].is_default);
    CHECK(with_chosen->items[2].hidden);
    CHECK(with_chosen->items[2].translation_lang == "pl");
    REQUIRE(set_game_variant_choice(*db, 1, 10, std::nullopt).has_value());

    // 8-11: wersja dołączonego wydania do wyboru; po rozdzieleniu gier wraca domyślna, bez błędu.
    REQUIRE(
        db->execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at, main_id) "
                    "VALUES(11, 'emu', 'nes', 'Mario II', 'mario ii', 1, 100, 10)")
            .has_value());
    REQUIRE(db->execute("INSERT INTO rom_variants(id, game_id, system_id, name) "
                        "VALUES(111, 11, 'nes', 'Mario II (Japan)')")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_files(variant_id, pkg_path, object_id) VALUES(111, 'j.nes', 1)")
                .has_value());
    CHECK(list_game_variants(*db, 1, 10)->items.size() == 3);
    REQUIRE(set_game_variant_choice(*db, 1, 10, 111).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->variant_id == 111);
    REQUIRE(db->execute("UPDATE games SET main_id = NULL WHERE id = 11").has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->variant_id == 101);
    CHECK_FALSE(list_game_variants(*db, 1, 10)->chosen.has_value());
    REQUIRE(set_game_variant_choice(*db, 1, 10, std::nullopt).has_value());

    empty_prefs.show_hidden_variants = true;
    empty_prefs.rom_languages = {"pl"};
    REQUIRE(put_user_emu_prefs(*db, 1, empty_prefs).has_value());
    CHECK(resolve_game_runtime(*db, 1, 10)->variant_id == 101);  // beta nigdy przed zwykłym wydaniem

    // list_runtime_packages wypełnia total_size i systems.
    const std::string fake_sha(32, 'm');
    auto ins_m = db->prepare("INSERT INTO manifests(sha256, size) VALUES(?1, 4096)");
    REQUIRE(ins_m.has_value());
    REQUIRE(ins_m->bind_blob(1, std::as_bytes(std::span(fake_sha))).has_value());
    REQUIRE(ins_m->step().has_value());
    auto ins_vu = db->prepare(
        "INSERT INTO version_units(version_id, unit_key, manifest_sha256) "
        "SELECT id, 'u', ?1 FROM package_versions WHERE package_id = 'core:nestopia:nightly'");
    REQUIRE(ins_vu.has_value());
    REQUIRE(ins_vu->bind_blob(1, std::as_bytes(std::span(fake_sha))).has_value());
    REQUIRE(ins_vu->step().has_value());

    const auto pkgs2 = list_runtime_packages(*db);
    REQUIRE(pkgs2.has_value());
    const auto it =
        std::ranges::find(pkgs2->items, "core:nestopia:nightly", &es::api::RuntimePackage::package);
    REQUIRE(it != pkgs2->items.end());
    CHECK(it->size == 4096);
    CHECK(std::ranges::find(it->systems, "nes") != it->systems.end());
}
