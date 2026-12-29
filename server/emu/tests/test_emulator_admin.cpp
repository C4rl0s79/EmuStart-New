#include "emu_fixture.hpp"

#include "es/srv/emu/emulator_admin.hpp"

#include <algorithm>

using namespace es::srv::emu;
using es::api::ErrorCode;
using es::srv::emu::test::Fixture;
using es::srv::emu::test::write_zip;

namespace {

const es::api::AdminEmulatorItem* item(const es::api::AdminEmulatorList& l, const std::string& id,
                                       bool core) {
    const auto it =
        std::ranges::find_if(l.items, [&](const auto& x) { return x.id == id && x.core == core; });
    return it == l.items.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("6b-9a: lista, zgoda ze skrotem, odrzucenie, wycofanie", "[fast][server][emu]") {
    Fixture f;
    es::srv::infra::JobStore jobs(f.db);
    EmulatorAdmin admin(f.db, f.store, jobs, f.catalog, f.dir / "dl", [] { return std::int64_t{5000}; });
    CHECK(admin.list().value().items.empty());  // pusta biblioteka ROM-ów
    REQUIRE(
        f.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                     "(1, 'emu', 'psx', 'A', 'a', 1, 1), (2, 'emu', 'fbneo', 'B', 'b', 1, 1)")
            .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (1, 1, 'psx', 'A'), "
                         "(2, 2, 'fbneo', 'B')")
                .has_value());
    f.asset = "duckstation-windows-x64-release.zip";
    write_zip(f.dir / "a.zip", {{"duck.exe", "exe"}});
    f.files["release.zip"] = f.dir / "a.zip";

    auto list = admin.list().value();
    REQUIRE(item(list, "duckstation", false) != nullptr);
    CHECK_FALSE(item(list, "duckstation", false)->version.has_value());  // jeszcze niepobrany
    CHECK(es::api::parse_admin_emulator_list(es::api::to_json(list)).value() == list);

    REQUIRE(f.check(f.duck) == "nowe wydanie, zatwierdzone");
    REQUIRE(f.pack(f.duck).starts_with("spakowany v1"));
    const auto first = *item(admin.list().value(), "duckstation", false);
    CHECK_FALSE(first.previous_version.has_value());
    CHECK(admin.revoke("duckstation", first.release_id.value_or(0), "t").error() == ErrorCode::conflict);
    write_zip(f.dir / "a.zip", {{"duck.exe", "exe2"}});
    f.tag = "v2";
    REQUIRE(f.check(f.duck) == "nowe wydanie, czeka na zatwierdzenie");
    list = admin.list().value();
    const auto duck = *item(list, "duckstation", false);
    CHECK(duck.version == "v1");
    CHECK(duck.size == 3);  // „exe” + pusty portable.txt
    CHECK(duck.pending_version == "v2");
    CHECK(duck.hold_reason == es::api::ReleaseHoldReason::manual_policy);
    CHECK(es::api::parse_admin_emulator_list(es::api::to_json(list)).value() == list);

    const std::int64_t v2 = duck.pending_id.value_or(0);
    const std::string sha = duck.pending_sha256.value_or("");
    CHECK(admin.approve("duckstation", v2, {std::string(64, '0')}, "t").error() == ErrorCode::hash_mismatch);
    CHECK(admin.approve("pcsx2", v2, {sha}, "t").error() == ErrorCode::not_found);
    CHECK(admin.revoke("duckstation", v2, "t").error() == ErrorCode::conflict);
    REQUIRE(admin.approve("duckstation", v2, {sha}, "t").has_value());
    CHECK(admin.approve("duckstation", v2, {sha}, "t").error() == ErrorCode::conflict);
    CHECK(jobs.active(es::api::ServerJobKind::emu_ingest, "").value().has_value());
    REQUIRE(f.pack(f.duck).starts_with("spakowany v2"));

    // 8-45: poprzednia wersja przeżywa sprzątanie długo po dobie.
    list = admin.list().value();
    CHECK(item(list, "duckstation", false)->previous_version == "v1");
    CHECK(es::api::parse_admin_emulator_list(es::api::to_json(list)).value() == list);
    REQUIRE(f.store.gc_freeze(std::int64_t{400} * 24 * 3600 * 1000).has_value());
    CHECK(item(admin.list().value(), "duckstation", false)->previous_version == "v1");

    // 8-86: wycofanie, którego nie da się dokończyć, niczego nie zmienia.
    REQUIRE(
        f.db.execute("CREATE TRIGGER pelny BEFORE INSERT ON audit_log BEGIN SELECT RAISE(ABORT, 'x'); END")
            .has_value());
    CHECK(admin.revoke("duckstation", v2, "t").error() == ErrorCode::internal);
    CHECK(item(admin.list().value(), "duckstation", false)->version == "v2");
    CHECK(item(admin.list().value(), "duckstation", false)->previous_version == "v1");
    REQUIRE(f.db.execute("DROP TRIGGER pelny").has_value());

    // Wycofanie: wraca v1, a v2 nie jest pobierane od nowa.
    REQUIRE(admin.revoke("duckstation", v2, "t").has_value());
    CHECK(item(admin.list().value(), "duckstation", false)->version == "v1");
    CHECK(item(admin.list().value(), "duckstation", false)->release_id == duck.release_id);
    CHECK_FALSE(item(admin.list().value(), "duckstation", false)->previous_version.has_value());
    CHECK(f.check(f.duck) == "wersja odrzucona, czekam na następną");

    f.tag = "v3";
    REQUIRE(f.check(f.duck) == "nowe wydanie, czeka na zatwierdzenie");
    const std::int64_t v3 = item(admin.list().value(), "duckstation", false)->pending_id.value_or(0);
    REQUIRE(admin.reject("duckstation", v3, "t").has_value());
    CHECK_FALSE(std::filesystem::exists(download_dir(f.dir / "dl", "duckstation", "v3")));
    CHECK(f.check(f.duck) == "wersja odrzucona, czekam na następną");

    // Rdzeń z polityką `manual`: nowsza wersja dopiero po decyzji administratora.
    std::ranges::find(f.catalog.cores, "fbneo", &CoreDef::name)->update_policy =
        es::api::UpdatePolicy::manual;
    REQUIRE(item(admin.list().value(), "fbneo", true) != nullptr);
    CHECK(admin.update_core("nieznany", "t").error() == ErrorCode::not_found);
    REQUIRE(admin.update_core("fbneo", "t").has_value());
    CHECK(jobs.active(es::api::ServerJobKind::emu_check, "core:fbneo").value().has_value());
    const NeededItem fbneo{{}, "fbneo", {"fbneo"}};
    write_zip(f.dir / "fb.zip", {{"fbneo_libretro.dll", test::core_dll()}});
    f.files["fbneo_libretro"] = f.dir / "fb.zip";
    REQUIRE(f.check(fbneo) == "pobrany");
    REQUIRE(f.pack(fbneo).starts_with("spakowany"));
    f.stamp = "Wed, 23 Dec 2026 06:38:04 GMT";
    CHECK(f.check(fbneo) == "nowa wersja czeka na zatwierdzenie");
    list = admin.list().value();
    CHECK(item(list, "fbneo", true)->pending_version == "nightly-20261223");  // 7-21: widoczna w panelu
    CHECK(item(list, "fbneo", true)->hold_reason == es::api::ReleaseHoldReason::manual_policy);
    CHECK_FALSE(item(list, "fbneo", true)->pending_id.has_value());
    CHECK(es::api::parse_admin_emulator_list(es::api::to_json(list)).value() == list);
    CHECK(check_item(f.db, f.catalog, f.net, f.dir / "dl", fbneo, 1, true).value().outcome == "pobrany");
    CHECK_FALSE(item(admin.list().value(), "fbneo", true)->pending_version.has_value());

    auto log = f.db.prepare("SELECT COUNT(*) FROM audit_log WHERE action LIKE 'emulator.%'");
    REQUIRE(log->step().value());
    CHECK(log->column_int(0) == 4);
}
