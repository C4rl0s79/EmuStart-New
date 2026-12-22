#include "emu_fixture.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/emu/bios_store.hpp"

#include <algorithm>
#include <fstream>

using namespace es::srv::emu;
using es::srv::emu::test::Fixture;
using es::srv::emu::test::write_zip;
namespace fs = std::filesystem;

namespace {

void write(const fs::path& p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string md5_of(std::string_view text) {
    return es::crypto::to_hex(es::crypto::md5(text));
}

const BiosItem* find(const std::vector<BiosItem>& items, std::string_view path) {
    const auto it = std::ranges::find_if(items, [&](const BiosItem& x) { return x.file.path == path; });
    return it == items.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("6b-9b: parser .info - wymagane, MD5, niebezpieczne sciezki", "[fast][server][emu]") {
    const std::string sum(32, 'a');
    const auto info = parse_core_info(
        "display_version = \"1.0\"\r\n"
        "firmware_count = 5\n"
        "firmware0_path = \"kick34005.A500\"\n"
        "firmware0_opt = \"false\"\n"
        "firmware1_path = \"../evil.bin\"\n"
        "firmware2_path = \"dc\\dc_boot.bin\"\n"
        "firmware2_opt = \"true\"\n"
        "firmware3_path = \"C:/x.bin\"\n"
        "firmware4_path = \"a/b/c/d/e.bin\"\n"
        "notes = \"(!) kick34005.A500 (md5): zle|(!) dc_boot.bin (md5): " +
        sum + "|(!) inny (md5)\"\n");
    CHECK(info.display_version == "1.0");
    REQUIRE(info.firmware.size() == 2);
    CHECK(info.firmware[0].path == "kick34005.A500");
    CHECK(info.firmware[0].required);
    CHECK_FALSE(info.firmware[0].md5.has_value());
    CHECK(info.firmware[1].path == "dc/dc_boot.bin");
    CHECK_FALSE(info.firmware[1].required);
    CHECK(es::crypto::to_hex(info.firmware[1].md5.value_or(es::crypto::Md5Digest{})) == sum);
    CHECK(parse_core_info("").firmware.empty());
}

TEST_CASE("6b-9b: folder BIOS-ow, stan plikow i pakiet bios:all", "[fast][server][emu]") {
    Fixture f;
    REQUIRE(
        f.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                     "(1, 'emu', 'psx', 'A', 'a', 1, 1), (2, 'emu', 'ps2', 'B', 'b', 1, 1)")
            .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (1, 1, 'psx', 'A'), "
                         "(2, 2, 'ps2', 'B')")
                .has_value());
    const auto items = [&] { return bios_items(f.db, f.store, f.catalog).value(); };
    CHECK(find(items(), "scph5501.bin") == nullptr);  // RetroArch jeszcze niespakowany
    CHECK(package_bios(f.db, f.store, f.catalog, 1).value() == "folder nie wybrany");

    // Pakiet RetroArcha z `.info` rdzenia swanstation (z tych samych plików korzysta DuckStation).
    write_zip(f.dir / "ra.zip", {{"RetroArch-Win64/retroarch.exe", "ra"}});
    write_zip(f.dir / "info.zip", {{"swanstation_libretro.info",
                                    "firmware0_path = \"scph5501.bin\"\nfirmware0_opt = \"true\"\n"
                                    "firmware1_path = \"scph5502.bin\"\nfirmware1_opt = \"false\"\n"
                                    "firmware2_path = \"ps1_rom.bin\"\nfirmware2_opt = \"true\"\n"
                                    "notes = \"(!) scph5501.bin (md5): " +
                                        md5_of("us") + "|(!) ps1_rom.bin (md5): " + md5_of("ps3") + "\"\n"}});
    f.files = {{"RetroArch.7z", f.dir / "ra.zip"}, {"info.zip", f.dir / "info.zip"}};
    const NeededItem ra{"retroarch", {}, {"psx"}};
    REQUIRE_FALSE(f.check(ra).starts_with("blad"));
    REQUIRE(f.pack(ra).starts_with("spakowany"));

    auto list = items();
    REQUIRE(find(list, "scph5502.bin") != nullptr);
    CHECK(find(list, "scph5502.bin")->file.required);
    CHECK_FALSE(find(list, "scph5502.bin")->size.has_value());
    CHECK(std::ranges::contains(find(list, "scph5501.bin")->used_by, "DuckStation"));
    CHECK(find(list, "pcsx2/bios/*.bin") != nullptr);  // brak BIOS-u PS2

    const fs::path dir = f.dir / "bios";
    write(dir / "scph5501.bin", "us");
    write(dir / "ps1_rom.bin", "inny zrzut");
    write(dir / "pcsx2/bios/ps2.bin", "ps2");
    write(dir / "niepotrzebny.iso", "x");
    REQUIRE(set_bios_folder(f.db, es::common::utf8_of(dir)).has_value());
    list = items();
    CHECK(find(list, "scph5501.bin")->md5_ok == true);
    CHECK(find(list, "ps1_rom.bin")->md5_ok == false);
    CHECK(find(list, "pcsx2/bios/ps2.bin")->size == 3);
    CHECK(find(list, "pcsx2/bios/*.bin") == nullptr);

    CHECK(package_bios(f.db, f.store, f.catalog, 10).value() == "spakowane pliki: 3");
    const auto files = f.package_files("bios:all");
    CHECK(files.size() == 3);
    CHECK(files.contains("pcsx2/bios/ps2.bin"));
    CHECK_FALSE(files.contains("niepotrzebny.iso"));
    CHECK(package_bios(f.db, f.store, f.catalog, 20).value() == "bez zmian");

    // Odłączony folder nie zabiera pakietu klientom.
    fs::remove_all(dir);
    CHECK(package_bios(f.db, f.store, f.catalog, 30).value() == "brak plików, pakiet bez zmian");
    CHECK(f.package_files("bios:all").size() == 3);
    REQUIRE(set_bios_folder(f.db, std::nullopt).has_value());
    CHECK_FALSE(bios_folder(f.db).value().has_value());
}
