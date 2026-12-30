// A3: wybór emulatora na Androidzie i plik ustawień gracza dla RetroArcha.
#include "es/cli/app/device_launch.hpp"

#include <catch2/catch_test_macros.hpp>
#include <process.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

namespace app = es::cli::app;
namespace api = es::api;
namespace fs = std::filesystem;

TEST_CASE("A3: gra dostaje emulator i rdzen z tego urzadzenia", "[fast][client]") {
    api::RuntimeResolution rt;
    rt.launch_profile.family = api::EmulatorFamily::retroarch;
    rt.core = "core:snes9x:nightly";
    CHECK(app::device_game(rt).value().core == "snes9x");
    rt.core = "core:mupen64plus_next:nightly";
    CHECK(app::device_game(rt).value().core == "mupen64plus_next_gles3");
    CHECK(app::device_game(rt).value().save_core == "mupen64plus_next_libretro");

    // Na komputerze osobny emulator: pierwszy rdzeń z listy gry.
    rt.core.reset();
    rt.launch_profile.family = api::EmulatorFamily::duckstation;
    CHECK_FALSE(app::device_game(rt).has_value());
    rt.options = {{{"duckstation", std::nullopt, api::ReleaseChannel::stable}, "DuckStation", true},
                  {{"retroarch", "swanstation", api::ReleaseChannel::stable}, "RetroArch", false}};
    CHECK(app::device_game(rt).value().family == "retroarch");
    CHECK(app::device_game(rt).value().core == "swanstation");
    rt.options.back().choice.core = "../x";  // nazwa z serwera trafia do ścieżki biblioteki
    CHECK_FALSE(app::device_game(rt).has_value());

    rt.launch_profile.family = api::EmulatorFamily::pcsx2;
    CHECK(app::device_game(rt).value().family == "armsx2");
}

TEST_CASE("A4: zapisy z RetroArcha urzadzenia sa kopiowane do folderu gracza", "[fast][client]") {
    const fs::path dir = fs::temp_directory_path() / ("es_device_saves_" + std::to_string(_getpid()));
    const fs::path retro = dir / "RetroArch";
    const auto put = [&](const char* name, const std::string& text) {
        fs::create_directories((retro / name).parent_path());
        std::ofstream(retro / name, std::ios::binary) << text;
    };
    put("saves/Beetle PSX HW/Gra (Europe).srm", "karta");
    put("saves/SwanStation/Gra (Europe).srm", "inny rdzen");
    put("saves/psx/Gra (Europe).rtc", "system");
    put("saves/Gra (Europe) 2.srm", "inna gra");
    put("saves/Gra (Europe).cfg", "nie zapis");
    put("states/Beetle PSX HW/Gra (Europe).state.auto", "stan");
    put("states/Beetle PSX HW/Gra (Europe).state.auto.png", "obraz");
    put("states/psx/Gra (Europe).state1", "nieznany rdzen");
    const fs::path to = dir / "gracz";
    CHECK(app::copy_own_saves(retro, "mednafen_psx_hw", "psx", "Gra (Europe)", to, "lista").value() == 4);
    std::set<std::string> have;
    for (const auto& f : fs::recursive_directory_iterator(to)) {
        if (f.is_regular_file()) {
            have.insert(f.path().lexically_relative(to).generic_string());
        }
    }
    CHECK(have == std::set<std::string>{"lista.rtc", "lista.srm", "states/lista.state.auto",
                                        "states/lista.state.auto.png"});
    CHECK(fs::file_size(to / "lista.srm") == 5);
    CHECK(fs::exists(retro / "saves/Beetle PSX HW/Gra (Europe).srm"));
    CHECK(app::copy_own_saves(dir / "brak", "snes9x", "snes", "Gra", dir / "nic", "Gra").value() == 0);
    CHECK_FALSE(fs::exists(dir / "nic"));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("A3: plik gracza zachowuje jego zmiany i dolacza plik RetroArcha", "[fast][client]") {
    const fs::path dir = fs::temp_directory_path() / ("es_device_launch_" + std::to_string(_getpid()));
    const fs::path file = dir / "gracz" / "retroarch.cfg";
    const auto text = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    REQUIRE(app::write_player_config(file, "/a/retroarch.cfg").has_value());
    const std::string fresh = text();
    CHECK(fresh == "quit_on_close_content = \"2\"\n#include \"/a/retroarch.cfg\"\n");
    {
        std::ofstream out(file, std::ios::binary);
        out << "video_smooth = \"true\"\nquit_on_close_content = \"0\"\n#include \"/a/retroarch.cfg\"\n";
    }
    REQUIRE(app::write_player_config(file, "/b/retroarch.cfg").has_value());
    CHECK(text() ==
          "video_smooth = \"true\"\nquit_on_close_content = \"2\"\n#include \"/b/retroarch.cfg\"\n");
    {
        std::ofstream out(file, std::ios::binary);
        out << "network_cmd_enable = \"true\"\nlibretro_directory = \"/x\"\ncheevos_token = \"t\"\n"
               "video_smooth = \"true\"\n";
    }
    REQUIRE(app::write_player_config(file, "/b/retroarch.cfg").has_value());
    CHECK(text() ==
          "video_smooth = \"true\"\nquit_on_close_content = \"2\"\n#include \"/b/retroarch.cfg\"\n");

    // Folder zapisów z tego startu zastępuje poprzedni.
    REQUIRE(app::write_player_config(file, "/b/retroarch.cfg", {{"savefile_directory", "/s1"}}).has_value());
    REQUIRE(app::write_player_config(file, "/b/retroarch.cfg", {{"savefile_directory", "/s2"}}).has_value());
    CHECK(text() ==
          "video_smooth = \"true\"\nsavefile_directory = \"/s2\"\nquit_on_close_content = \"2\"\n"
          "#include \"/b/retroarch.cfg\"\n");

    // Pliku, którego nie da się bezpiecznie wczytać, nie nadpisujemy.
    std::ofstream(file, std::ios::binary) << std::string(1024 * 1024 + 1, 'a');
    CHECK_FALSE(app::write_player_config(file, "/b/retroarch.cfg").has_value());
    CHECK(fs::file_size(file) == 1024 * 1024 + 1);
    std::error_code ec;
    fs::remove_all(dir, ec);
}
