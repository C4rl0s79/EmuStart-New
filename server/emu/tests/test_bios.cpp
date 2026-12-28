#include "emu_fixture.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/emu/bios_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>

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

    // Pliki w innych podfolderach: PS2 po zawartości, pozostałe po nazwie i sumie; układ pakietu bez zmian.
    fs::remove_all(dir / "pcsx2");
    fs::remove(dir / "scph5501.bin");
    write(dir / "inny/scph5501.bin", "zla suma");
    write(dir / "psx/SCPH5501.BIN", "us");
    std::string ps2(std::size_t{4} << 20U, 'x');
    write(dir / "ps2_bios/losowy.bin", ps2);
    ps2.replace(16, 6, std::string("RESET\0", 6));
    write(dir / "ps2_bios/PS2 V6.bin", ps2);
    write(dir / "ps2_bios/PS2 V6.NVM", "nvm");
    write(dir / "ps2_bios/rom1.bin", "rom1");
    list = items();
    CHECK(find(list, "scph5501.bin")->md5_ok == true);
    CHECK(find(list, "scph5501.bin")->source == fs::path("psx/SCPH5501.BIN").make_preferred());
    CHECK(find(list, "pcsx2/bios/PS2 V6.bin")->source == fs::path("ps2_bios/PS2 V6.bin").make_preferred());
    CHECK(find(list, "pcsx2/bios/PS2 V6.bin")->file.required);
    CHECK_FALSE(find(list, "pcsx2/bios/PS2 V6.NVM")->file.required);
    CHECK(find(list, "pcsx2/bios/rom1.bin") == nullptr);
    CHECK(find(list, "pcsx2/bios/losowy.bin") == nullptr);
    CHECK(package_bios(f.db, f.store, f.catalog, 25).value() == "spakowane pliki: 4");
    CHECK(f.package_files("bios:all").contains("pcsx2/bios/PS2 V6.bin"));
    CHECK(f.package_files("bios:all").contains("scph5501.bin"));

    // Odłączony folder nie zabiera pakietu klientom.
    fs::remove_all(dir);
    CHECK(package_bios(f.db, f.store, f.catalog, 30).value() == "brak plików, pakiet bez zmian");
    CHECK(f.package_files("bios:all").size() == 4);
    REQUIRE(set_bios_folder(f.db, std::nullopt).has_value());
    CHECK_FALSE(bios_folder(f.db).value().has_value());
}

TEST_CASE("8-48: rdzen dostaje caly folder plikow systemowych", "[fast][server][emu]") {
    Fixture f;
    REQUIRE(
        f.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                     "(1, 'emu', 'msx2', 'A', 'a', 1, 1)")
            .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (1, 1, 'msx2', 'A')")
                .has_value());
    write_zip(f.dir / "ra.zip", {{"RetroArch-Win64/retroarch.exe", "ra"}});
    write_zip(f.dir / "info.zip",
              {{"bluemsx_libretro.info",
                "firmware0_path = \"Machines/Shared Roms/MSX.rom\"\nfirmware0_opt = \"false\"\n"
                "firmware1_path = \"fbneo/pgm.zip\"\nfirmware2_path = \"dc/bios.rom\"\n"}});
    f.files = {{"RetroArch.7z", f.dir / "ra.zip"}, {"info.zip", f.dir / "info.zip"}};
    const NeededItem ra{"retroarch", {}, {"msx2"}};
    REQUIRE_FALSE(f.check(ra).starts_with("blad"));
    REQUIRE(f.pack(ra).starts_with("spakowany"));

    const fs::path dir = f.dir / "bios";
    write(dir / "Machines/Shared Roms/msx.ROM", "rom");  // ta sama nazwa inną wielkością liter: jeden plik
    write(dir / "Machines/MSX2 - Philips/config.ini", "ini");
    write(dir / "Machines inne/x.rom", "x");
    write(dir / "mame/PGM.zip", "pgm");
    write(dir / "inna konsola/bios.rom", "x");
    REQUIRE(set_bios_folder(f.db, es::common::utf8_of(dir)).has_value());
    const auto list = bios_items(f.db, f.store, f.catalog).value();
    REQUIRE(find(list, "Machines/MSX2 - Philips/config.ini") != nullptr);
    CHECK(find(list, "Machines/MSX2 - Philips/config.ini")->folder == "Machines");
    CHECK(find(list, "Machines/Shared Roms/MSX.rom")->folder.empty());
    CHECK(find(list, "Machines inne/x.rom") == nullptr);
    // 8-62: archiwum wystarczy w jednym miejscu, a sama nazwa zwykłego pliku niczego nie dowodzi.
    CHECK(find(list, "fbneo/pgm.zip")->source == fs::path("mame/PGM.zip").make_preferred());
    CHECK_FALSE(find(list, "dc/bios.rom")->size.has_value());
    REQUIRE(find(list, "Databases/*") != nullptr);  // brakujący folder widać w panelu
    CHECK(find(list, "Databases/*")->file.required);
    CHECK(package_bios(f.db, f.store, f.catalog, 1).value() == "spakowane pliki: 3");
    CHECK(f.package_files("bios:all").contains("Machines/MSX2 - Philips/config.ini"));
}

TEST_CASE("8-61: pliki systemowe MAME z folderu BIOS-ow", "[fast][server][emu]") {
    Fixture f;
    REQUIRE(
        f.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                     "(1, 'emu', 'mame', 'A', 'a', 1, 1)")
            .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (1, 1, 'mame', 'A')")
                .has_value());
    REQUIRE(f.db.execute("INSERT INTO arcade_sets(name, title, parent, romof, support) VALUES "
                         "('mslug', 'M', '', 'neogeo', 1), ('mslugb', 'M', 'mslug', 'mslug', 1), "
                         "('orlegend', 'O', '', 'pgm', 1), ('gutsn', 'G', '', 'skns', 1)")
                .has_value());
    const fs::path dir = f.dir / "bios";
    write(dir / "mame/NeoGeo.zip", "stary");
    write(dir / "mame/bios/neogeo.zip", "neogeo");  // właściwe miejsce wygrywa
    write(dir / "mame/pgm.zip", "pgm");
    write(dir / "mame/mslug.zip", "rodzic, nie plik systemowy");
    write(dir / "mame/artwork/pgm.zip", "x");
    write(dir / "fbneo/neogeo.zip", "inna wersja");
    write(dir / "skns.zip", "jedna kopia");  // poza folderem MAME, 8-62
    REQUIRE(set_bios_folder(f.db, es::common::utf8_of(dir)).has_value());
    const auto list = bios_items(f.db, f.store, f.catalog).value();
    REQUIRE(find(list, "mame/bios/neogeo.zip") != nullptr);
    CHECK(find(list, "mame/bios/neogeo.zip")->size == 6);
    CHECK(find(list, "mame/bios/neogeo.zip")->folder == "mame");
    REQUIRE(find(list, "mame/bios/pgm.zip") != nullptr);
    CHECK_FALSE(find(list, "mame/bios/pgm.zip")->file.required);
    CHECK(find(list, "mame/bios/mslug.zip") == nullptr);
    CHECK(find(list, "mame/bios/skns.zip")->source == fs::path("skns.zip"));
    CHECK(package_bios(f.db, f.store, f.catalog, 1).value() == "spakowane pliki: 3");
    CHECK(f.package_files("bios:all").contains("mame/bios/pgm.zip"));
}

TEST_CASE("8-34: pliki systemowe emulatora samodzielnego maja wlasny pakiet", "[fast][server][emu]") {
    Fixture f;
    REQUIRE(
        f.db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                     "(1, 'emu', 'xbox', 'A', 'a', 1, 1), (2, 'emu', 'ps3', 'B', 'b', 1, 1)")
            .has_value());
    REQUIRE(f.db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (1, 1, 'xbox', 'A'), "
                         "(2, 2, 'ps3', 'B')")
                .has_value());
    auto catalog = f.catalog;
    const auto xemu = std::ranges::find(catalog.emulators, "xemu", &EmulatorDef::id);
    REQUIRE(xemu != catalog.emulators.end());
    REQUIRE(xemu->firmware.size() == 2);
    xemu->firmware = {{"start.bin", true, es::crypto::md5("start"), 5},
                      {"flash.bin", true, es::crypto::md5("flash!"), 6}};
    const auto items = [&] { return bios_items(f.db, f.store, catalog).value(); };
    REQUIRE(find(items(), "start.bin") != nullptr);  // brak widoczny w panelu bez pakietu RetroArcha
    CHECK(find(items(), "start.bin")->used_by == std::vector<std::string>{"xemu"});
    CHECK(find(items(), "PS3UPDAT.PUP")->file.required);

    const fs::path dir = f.dir / "bios";
    write(dir / "xbox/inna nazwa.rom", "start");
    write(dir / "zly.rom", "zlyyy");
    write(dir / "flash.bin", "zly plik");
    write(dir / "ps3/ps3updat.pup", "dowolna wersja");
    REQUIRE(set_bios_folder(f.db, es::common::utf8_of(dir)).has_value());
    CHECK(find(items(), "start.bin")->source == fs::path("xbox/inna nazwa.rom").make_preferred());
    CHECK(find(items(), "flash.bin")->md5_ok == false);

    REQUIRE(package_bios(f.db, f.store, catalog, 10).value() == "spakowane pliki: 2");
    CHECK(f.package_files("bios:xemu").size() == 1);  // zła suma odrzucona
    CHECK(f.package_files("bios:xemu").contains("start.bin"));
    CHECK(f.package_files("bios:rpcs3").contains("PS3UPDAT.PUP"));
    CHECK(package_bios(f.db, f.store, catalog, 20).value() == "bez zmian");

    write(dir / "kopia/dobry.rom", "flash!");  // dobry zrzut pod inną nazwą wygrywa ze złym
    CHECK(find(items(), "flash.bin")->md5_ok == true);
    REQUIRE(package_bios(f.db, f.store, catalog, 30).has_value());
    CHECK(f.package_files("bios:xemu").size() == 2);
}

TEST_CASE("8-34: kazdy emulator z katalogu mowi, jakich plikow potrzebuje", "[fast][server][emu]") {
    std::ifstream in(fs::path(ES_SERVER_DATA_DIR) / "emulators.json", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto doc = boost::json::parse(text);
    for (const auto& e : doc.at("emulators").as_array()) {
        INFO(e.at("id").as_string());
        const auto* files = e.as_object().if_contains("firmware");
        REQUIRE(files != nullptr);
        CHECK((files->is_array() || files->as_string() == "core_info" || files->as_string() == "ps2"));
    }
}
