#include "es/srv/emu/bios_store.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace es::srv::emu;
namespace fs = std::filesystem;

TEST_CASE("6b-5: allowlista hostow, version_jump i SavestateRules (ADR 0004/0017)", "[fast][server][emu]") {
    CHECK(is_allowed_emu_host("api.github.com"));
    CHECK(is_allowed_emu_host("buildbot.libretro.com"));
    CHECK_FALSE(is_allowed_emu_host("evil.example.com"));

    CHECK_FALSE(is_version_jump("1.22.2", "1.23.0"));
    CHECK_FALSE(is_version_jump("1.22.2", "2.0.0"));
    CHECK(is_version_jump("1.22.2", "3.0.0"));

    // MAME zawsze manual_policy.
    EmulatorDef mame;
    mame.id = "mame";
    mame.family = es::api::EmulatorFamily::mame;
    mame.update_policy = es::api::UpdatePolicy::manual;
    const auto dm = evaluate_release(mame, "0.260", "0.261", "", "");
    CHECK(dm.state == es::api::EmulatorReleaseState::pending_approval);
    CHECK(dm.hold_reason == es::api::ReleaseHoldReason::manual_policy);

    // Pierwsza wersja (decyzja 2026-12-22): MAME czeka, reguła `manual` innego emulatora nie blokuje.
    CHECK(evaluate_release(mame, "", "0.260", "", "").state ==
          es::api::EmulatorReleaseState::pending_approval);
    EmulatorDef cemu;
    cemu.family = es::api::EmulatorFamily::cemu;
    CHECK(evaluate_release(cemu, "", "2.0", "", "").state == es::api::EmulatorReleaseState::approved);
    CHECK(evaluate_release(cemu, "2.0", "2.1", "", "").hold_reason ==
          es::api::ReleaseHoldReason::manual_policy);

    // PCSX2 major_minor (ps2states.py).
    EmulatorDef pcsx2;
    pcsx2.id = "pcsx2";
    pcsx2.family = es::api::EmulatorFamily::pcsx2;
    pcsx2.update_policy = es::api::UpdatePolicy::auto_;
    pcsx2.savestate_kind = es::api::SavestateRuleKind::source_constant;
    const auto dp_ok =
        evaluate_release(pcsx2, "2.0.0", "2.0.1", "0x9a510000", "0x9a510001", "", "major_minor");
    CHECK(dp_ok.state == es::api::EmulatorReleaseState::approved);
    const auto dp_bad =
        evaluate_release(pcsx2, "2.0.0", "2.1.0", "0x9a510000", "0x9a520000", "", "major_minor");
    CHECK(dp_bad.state == es::api::EmulatorReleaseState::pending_approval);
    CHECK(dp_bad.hold_reason == es::api::ReleaseHoldReason::savestate_incompatible);

    // DuckStation min_version.
    EmulatorDef duck;
    duck.id = "duckstation";
    duck.family = es::api::EmulatorFamily::duckstation;
    duck.update_policy = es::api::UpdatePolicy::auto_;
    duck.savestate_kind = es::api::SavestateRuleKind::source_constant;
    CHECK(evaluate_release(duck, "1.0.0", "1.1.0", "60", "62", "55", "min_version").state ==
          es::api::EmulatorReleaseState::approved);
    CHECK(evaluate_release(duck, "1.0.0", "1.1.0", "60", "65", "61", "min_version").hold_reason ==
          es::api::ReleaseHoldReason::savestate_incompatible);
}

TEST_CASE("6b-5: przypiety SHA-256 (T-26), revoke_release (T-86) i BiosStore", "[fast][server][emu]") {
    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    const auto emus = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), *systems);
    REQUIRE(emus.has_value());
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());

    ReleaseRecord rec;
    rec.emulator_id = "retroarch";
    rec.version = "1.22.2";
    rec.source_url = "https://buildbot.libretro.com/stable/1.22.2/windows/x86_64/RetroArch.7z";
    rec.sha256 = es::crypto::sha256("good-binary");
    rec.state = es::api::EmulatorReleaseState::approved;

    const auto id = record_emulator_release(*db, rec, 1000);
    REQUIRE(id.has_value());

    // T-26: ta sama wersja z innym SHA-256 -> odrzucona i oznaczona `rejected`.
    rec.sha256 = es::crypto::sha256("tampered-binary");
    CHECK_FALSE(record_emulator_release(*db, rec, 2000).has_value());
    auto st = db->query_text("SELECT state FROM emulator_releases WHERE id=1");
    REQUIRE(st.has_value());
    CHECK(*st == std::optional<std::string>("rejected"));

    // T-86: revoke_release.
    REQUIRE(revoke_emulator_release(*db, *id, 3000).has_value());
    st = db->query_text("SELECT state FROM emulator_releases WHERE id=1");
    REQUIRE(st.has_value());
    CHECK(*st == std::optional<std::string>("rejected"));

    // Parser .info + BiosStore.
    const auto info = parse_core_info(
        "display_version = \"1.0\"\n"
        "firmware0_path = \"kick34005.A500\"\n"
        "firmware1_path = \"../evil.bin\"\n");
    CHECK(info.display_version == "1.0");
    REQUIRE(info.firmware_paths.size() == 1);
    CHECK(info.firmware_paths[0] == "kick34005.A500");

    const std::string bios_data = "kickstart-rom";
    const auto bytes = std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bios_data.data()),
                                                     bios_data.size());
    REQUIRE(register_bios_file(*db, "amiga", "kick34005.A500", bytes, 4000).has_value());
    const auto list = list_bios_for_system(*db, "amiga");
    REQUIRE(list.has_value());
    REQUIRE(list->size() == 1);
    CHECK((*list)[0].filename == "kick34005.A500");
    CHECK((*list)[0].size == bios_data.size());
}
