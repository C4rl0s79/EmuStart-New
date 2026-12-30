// A3: wybór emulatora na Androidzie i plik ustawień gracza dla RetroArcha.
#include "es/cli/app/device_launch.hpp"

#include <catch2/catch_test_macros.hpp>
#include <process.h>

#include <filesystem>
#include <fstream>
#include <iterator>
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

    // Pliku, którego nie da się bezpiecznie wczytać, nie nadpisujemy.
    std::ofstream(file, std::ios::binary) << std::string(1024 * 1024 + 1, 'a');
    CHECK_FALSE(app::write_player_config(file, "/b/retroarch.cfg").has_value());
    CHECK(fs::file_size(file) == 1024 * 1024 + 1);
    std::error_code ec;
    fs::remove_all(dir, ec);
}
