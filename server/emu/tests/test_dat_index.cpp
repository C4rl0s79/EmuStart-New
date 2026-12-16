#include "es/srv/emu/dat_index.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::emu;

TEST_CASE("6b-4: parser Logiqx XML DAT i priorytet RomIdentity (ADR 0005)", "[fast][server][emu]") {
    const std::string xml = R"xml(
<datafile>
  <game name="Super Mario World (Europe)">
    <serial>SNSP-MW</serial>
    <rom name="smw.sfc" size="524288" crc="11223344" sha1="0123456789abcdef0123456789abcdef01234567"/>
  </game>
  <machine name="mslug2" cloneof="mslug">
    <rom name="mslug2.bin" size="1024" crc="aabbccdd"/>
  </machine>
</datafile>)xml";

    const auto parsed = parse_logiqx_dat(xml);
    REQUIRE(parsed.size() == 2);
    CHECK(parsed[0].name == "Super Mario World (Europe)");
    CHECK(parsed[0].serial == "SNSP-MW");
    CHECK(parsed[0].size == 524288);
    CHECK(parsed[0].crc32 == 0x11223344U);
    REQUIRE(parsed[0].sha1.has_value());
    CHECK(parsed[1].set_name == "mslug");

    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());

    const auto dat_id = load_dat_to_db(*db, es::api::DatKind::no_intro, "snes", "2026", xml, 1000);
    REQUIRE(dat_id.has_value());
    // Review #4: ponowne wgranie tego samego DAT jest idempotentne.
    const auto dat_id2 = load_dat_to_db(*db, es::api::DatKind::no_intro, "snes", "2026", xml, 2000);
    REQUIRE(dat_id2.has_value());
    CHECK(*dat_id2 == *dat_id);

    // 1. dat_sha1 wygrywa nad wszystkim.
    const auto m1 =
        resolve_rom_identity(*db, "snes", parsed[0].sha1, 0x11223344U, 524288, "", "SNSP-MW", {}, "fallback");
    REQUIRE(m1.has_value());
    CHECK(m1->method == es::api::RomIdentityMethod::dat_sha1);
    CHECK(m1->matched_name == "Super Mario World (Europe)");

    // 2. dat_crc32_size bez sha1.
    const auto m2 =
        resolve_rom_identity(*db, "snes", std::nullopt, 0x11223344U, 524288, "", "", {}, "fallback");
    REQUIRE(m2.has_value());
    CHECK(m2->method == es::api::RomIdentityMethod::dat_crc32_size);

    // 3. arcade_set.
    const auto m3 = resolve_rom_identity(*db, "snes", std::nullopt, std::nullopt, std::nullopt, "mslug", "",
                                         {}, "fallback");
    REQUIRE(m3.has_value());
    CHECK(m3->method == es::api::RomIdentityMethod::arcade_set);

    // 4. disc_serial.
    const auto m4 = resolve_rom_identity(*db, "snes", std::nullopt, std::nullopt, std::nullopt, "", "SNSP-MW",
                                         {}, "fallback");
    REQUIRE(m4.has_value());
    CHECK(m4->method == es::api::RomIdentityMethod::disc_serial);

    // 5. file_sha256.
    const auto sha = es::crypto::sha256("xyz");
    const auto m5 =
        resolve_rom_identity(*db, "snes", std::nullopt, std::nullopt, std::nullopt, "", "", sha, "fallback");
    REQUIRE(m5.has_value());
    CHECK(m5->method == es::api::RomIdentityMethod::file_sha256);

    // 6. name (ostatnia deska ratunku).
    const auto m6 = resolve_rom_identity(*db, "snes", std::nullopt, std::nullopt, std::nullopt, "", "", {},
                                         "Unknown Game (USA)");
    REQUIRE(m6.has_value());
    CHECK(m6->method == es::api::RomIdentityMethod::name);
    CHECK(m6->value == "unknown game");
}
