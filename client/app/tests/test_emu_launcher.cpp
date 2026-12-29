#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/emu_launcher.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

fs::path make_temp_dir(const char* name) {
    std::string suffix = name;
#ifdef _WIN32
    suffix += "_" + std::to_string(::GetCurrentProcessId());
#endif
    const fs::path dir = fs::temp_directory_path() / "emustart_test_6b7" / suffix;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

std::string read_all(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

TEST_CASE("6b-7: emu_family, zip_native, supports_m3u i expand_emu_args", "[es_cli_app][fast]") {
    using namespace es::cli::app;
    CHECK(emu_family("retroarch.exe") == "retroarch");
    CHECK(emu_family("duckstation-qt-x64-ReleaseLTCG.exe") == "duckstation");
    CHECK(emu_family("pcsx2-qt.exe") == "pcsx2");
    CHECK(emu_family("Dolphin.exe") == "dolphin");

    CHECK(emu_zip_native("retroarch.exe"));
    CHECK(emu_zip_native("mame64.exe"));
    CHECK_FALSE(emu_zip_native("duckstation.exe"));

    CHECK(emu_supports_m3u("duckstation-qt.exe"));
    CHECK(emu_supports_m3u("retroarch.exe"));
    CHECK_FALSE(emu_supports_m3u("pcsx2-qt.exe"));

    const auto mame_args = expand_emu_args(default_emu_args_template("mame"), fs::path("C:/roms/mslug.zip"),
                                           fs::path("C:/e s/bios"));
    REQUIRE(mame_args.size() == 4);
    CHECK(mame_args[0] == "-rompath");
    CHECK(mame_args[1] == "C:/roms;C:/e s/bios/mame/bios");
    CHECK(mame_args[2] == "-skip_gameinfo");
    CHECK(mame_args[3] == "mslug");

    const auto ds_args =
        expand_emu_args(default_emu_args_template("duckstation"), fs::path("C:/roms/ff7.m3u"), {});
    REQUIRE(ds_args.size() == 3);
    CHECK(ds_args[0] == "-fullscreen");
    CHECK(ds_args[1] == "-nogui");
    CHECK(ds_args[2] == "C:/roms/ff7.m3u");
}

TEST_CASE(
    "6b-7: prepare_emu_launch (RetroArch appendconfig, DuckStation INI, .m3u, hardlink, save_locations)",
    "[es_cli_app][fast]") {
    using namespace es::cli::app;
    const fs::path root = make_temp_dir("launch");

    // 1. RetroArch + multi-disc .m3u + appendconfig bez junctionów.
    EmuLaunchRequest ra_req;
    ra_req.game_id = "emu:ps1:ff7";
    ra_req.variant_id = 42;
    ra_req.emulator_exe = root / "ra" / "retroarch.exe";
    ra_req.core_dll = root / "ra" / "cores" / "swanstation_libretro.dll";
    ra_req.multi_disc_paths = {root / "roms" / "FF7 (Disc 1).chd", root / "roms" / "FF7 (Disc 2).chd"};
    ra_req.save_dir = root / "saves" / "ps1";
    ra_req.state_dir = root / "states" / "ps1";
    ra_req.bios_dir = root / "bios";
    ra_req.config_dir = root / "cfg";

    const auto ra_spec = prepare_emu_launch(ra_req);
    REQUIRE(ra_spec.has_value());
    CHECK(ra_spec->family == "retroarch");
    CHECK(ra_spec->core_name == "swanstation_libretro");
    CHECK(ra_spec->effective_rom.extension() == ".m3u");
    CHECK(read_all(ra_spec->effective_rom).find("FF7 (Disc 2).chd") != std::string::npos);

    const std::string cfg = read_all(root / "cfg" / "retroarch_append.cfg");
    CHECK(cfg.find("savefile_directory = ") != std::string::npos);
    CHECK(cfg.find("savestate_directory = ") != std::string::npos);
    CHECK(cfg.find("system_directory = ") != std::string::npos);
    CHECK(cfg.find("core_updater_auto_backup = \"false\"") != std::string::npos);

    // 2. DuckStation INI (wyłączony AutoUpdater + przekierowanie MemoryCards).
    EmuLaunchRequest ds_req;
    ds_req.game_id = "emu:ps1:mgs";
    ds_req.variant_id = 7;
    ds_req.emulator_exe = root / "ds" / "duckstation-qt.exe";
    ds_req.rom_path = root / "roms" / "MGS.chd";
    ds_req.save_dir = root / "saves" / "ds";
    ds_req.state_dir = root / "states" / "ds";
    ds_req.bios_dir = root / "bios";
    ds_req.config_dir = root / "cfg";

    const auto ds_spec = prepare_emu_launch(ds_req);
    REQUIRE(ds_spec.has_value());
    CHECK(fs::exists(root / "ds" / "portable.txt"));
    const std::string ini = read_all(root / "ds" / "settings.ini");
    CHECK(ini.find("CheckAtStartup = false") != std::string::npos);
    CHECK(ini.find("ConfirmPowerOff = false") != std::string::npos);
    CHECK(ds_spec->session.at(root / "ds" / "settings.ini").contains("MemoryCards|Directory"));

    // 8-30: pełna wersja gry ze sklepu tylko na życzenie gracza.
    ds_req.emulator_exe = root / "xenia" / "xenia_canary.exe";
    CHECK(prepare_emu_launch(ds_req)->args.front() == "--fullscreen");
    ds_req.full_version = true;
    CHECK(prepare_emu_launch(ds_req)->args.front() == "--license_mask=1");
    CHECK(prepare_emu_launch(ds_req)->args.back() == es::common::utf8_of(ds_req.rom_path));

    // 8-72: sam emulator, bez gry i bez argumentów, które jej wymagają.
    for (const char* family :
         {"duckstation", "pcsx2", "rpcs3", "dolphin", "cemu", "ares", "mgba", "ppsspp", "azahar", "snes9x",
          "xemu", "shadps4", "mame", "flycast", "melonds", "xenia", "vita3k", "eden", "citron"}) {
        INFO(family);
        EmuLaunchRequest menu = ds_req;
        menu.menu = true;
        menu.rom_path.clear();
        menu.emulator_exe = root / "menu" / family / (std::string(family) + ".exe");
        const auto opened = prepare_emu_launch(menu);
        REQUIRE(opened.has_value());
        CHECK(opened->args.size() == (std::string_view(family) == "ares" ? 2 : 0));
        menu.menu = false;
        CHECK_FALSE(prepare_emu_launch(menu).has_value());
    }

    // 3. Deduplikacja ROM-u przez hardlink NTFS.
    const fs::path src_rom = root / "roms" / "orig.nes";
    const fs::path dst_rom = root / "roms" / "link.nes";
    fs::create_directories(src_rom.parent_path());
    {
        std::ofstream f(src_rom, std::ios::binary);
        f << "NES_ROM_BYTES";
    }
    const auto linked = link_or_copy_rom(src_rom, dst_rom);
    REQUIRE(linked.has_value());
    CHECK(read_all(dst_rom) == "NES_ROM_BYTES");
    // 8-116: bez dowiązania (limit 1024 na plik) kopia dostaje swoją nazwę dopiero w całości.
    const fs::path crowd = root / "tlok";
    fs::create_directories(crowd);
    std::error_code full;
    for (int i = 0; i < 1100 && !full; ++i) {
        fs::create_hard_link(src_rom, crowd / std::to_string(i), full);
    }
    REQUIRE(full);
    const fs::path copied = root / "roms" / "skopiowany.nes";
    std::ofstream(root / "roms" / "skopiowany.nes.es-part", std::ios::binary) << "resztka po zaniku pradu";
    CHECK(link_or_copy_rom(src_rom, copied) == false);
    CHECK(read_all(copied) == "NES_ROM_BYTES");
    CHECK_FALSE(fs::exists(root / "roms" / "skopiowany.nes.es-part"));
    fs::remove_all(crowd);
    // 8-62: brakujący plik i kopia o tej samej treści stają się dowiązaniem, inna treść zostaje.
    const fs::path same = root / "roms" / "kopia.nes";
    const fs::path other = root / "roms" / "inny.nes";
    std::ofstream(same, std::ios::binary) << "NES_ROM_BYTES";
    std::ofstream(other, std::ios::binary) << "NES_ROM_INNYY";
    share_file(src_rom, same);
    share_file(src_rom, other);
    share_file(src_rom, root / "roms" / "nowy" / "x.nes");
    CHECK(fs::equivalent(src_rom, same));
    CHECK(read_all(other) == "NES_ROM_INNYY");
    CHECK(fs::equivalent(src_rom, root / "roms" / "nowy" / "x.nes"));
    CHECK_FALSE(fs::exists(root / "roms" / "kopia.nes.es-link"));

    // 4. Zapis w `save_locations` bazy klienta.
    {
        auto db = es::cli::infra::open_client_db(root / "client.db");
        REQUIRE(db.has_value());
        const auto rec = record_emu_save_location(*db, ra_req, *ra_spec, "SCUS-94163");
        REQUIRE(rec.has_value());
        auto q =
            db->prepare("SELECT serial, emu_family, core FROM save_locations WHERE game_id = 'emu:ps1:ff7'");
        REQUIRE(q.has_value());
        REQUIRE(q->step().value_or(false));
        CHECK(q->column_text(0) == "SCUS-94163");
        CHECK(q->column_text(1) == "retroarch");
        CHECK(q->column_text(2) == "swanstation_libretro");
    }

    std::error_code ec;
    fs::remove_all(root, ec);
}
