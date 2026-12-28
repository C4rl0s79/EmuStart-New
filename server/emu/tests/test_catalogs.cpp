#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>

using namespace es::srv::emu;
namespace fs = std::filesystem;

TEST_CASE("6b-1: ladowanie prawdziwych katalogow server/data/*.json, aliasy i seed bazy",
          "[fast][server][emu]") {
    const fs::path data_dir(ES_SERVER_DATA_DIR);
    const auto systems = load_systems_file(data_dir / "systems.json");
    REQUIRE(systems.has_value());
    CHECK(systems->systems.size() >= 70);

    // ADR 0004: deduplikacja x360->xbox360, tg16->pcengine; oba amigawhd* osobno.
    REQUIRE(systems->find("x360") != nullptr);
    CHECK(systems->find("x360")->id == "xbox360");
    REQUIRE(systems->find("tg16") != nullptr);
    CHECK(systems->find("tg16")->id == "pcengine");
    REQUIRE(systems->find("amigawhdgames") != nullptr);
    REQUIRE(systems->find("amigawhddemos") != nullptr);
    CHECK(systems->family_of("amigawhdgames") == "computer");
    CHECK(systems->family_of("mame") == "arcade");
    CHECK(systems->family_of("nieznany_system") == "other");
    // Switch, 3DS, PS4 (decyzja użytkownika 2026-12-22): foldery ES-DE i aliasy.
    REQUIRE(systems->find("switch") != nullptr);
    CHECK(systems->find("nsw")->plat == "NSW");
    CHECK(systems->find("3ds")->id == "n3ds");
    CHECK(systems->find("ps4")->plat == "PS4");

    const auto emus = load_emulators_dir(data_dir, *systems);
    REQUIRE(emus.has_value());
    CHECK(emus->emulators.size() == 20);  // 6b-8a: + Eden, Citron, Azahar, Xenia, shadPS4 (katalog NXT)
    CHECK(emus->cores.size() >= 40);

    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());
    // Idempotentność: drugie wywołanie nie zwraca błędu ani duplikatów.
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());
}

TEST_CASE("8-44: rdzenie aktualizuja sie same, MAME po pierwszej wersji czeka na zgode",
          "[fast][server][emu]") {
    const auto systems = load_systems_file(std::filesystem::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    const auto emus = load_emulators_dir(std::filesystem::path(ES_SERVER_DATA_DIR), *systems);
    REQUIRE(emus.has_value());
    CHECK(std::ranges::all_of(emus->cores,
                              [](const auto& x) { return x.update_policy == es::api::UpdatePolicy::auto_; }));
    const auto mame = std::ranges::find(emus->emulators, "mame", &EmulatorDef::id);
    REQUIRE(mame != emus->emulators.end());
    CHECK(evaluate_release(*mame, "", "mame0288", "", "").state == es::api::EmulatorReleaseState::approved);
    CHECK(evaluate_release(*mame, "mame0288", "mame0289", "", "").state ==
          es::api::EmulatorReleaseState::pending_approval);
}
