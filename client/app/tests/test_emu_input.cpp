#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/emu_input.hpp"
#include "es/cli/infra/game_window.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace app = es::cli::app;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("es_emu_input_" + std::to_string(GetCurrentProcessId()));
    TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    void write(const fs::path& rel, const std::string& text) const {
        fs::create_directories((path / rel).parent_path());
        std::ofstream(path / rel, std::ios::binary) << text;
    }
};

}  // namespace

TEST_CASE("6b-21: PCSX2 i DuckStation dostaja pada XInput i skroty, gdy ich nie maja", "[es_cli_app][fast]") {
    const TempDir dir;
    struct Case {
        const char* family;
        const char* file;
        const char* type;
        const char* next;
        const char* prev;
    };
    for (const Case& c : {Case{"pcsx2", "inis/PCSX2.ini", "DualShock2", "F2", "SHIFT+F2"},
                          Case{"duckstation", "settings.ini", "AnalogController", "F4", "F3"}}) {
        INFO(c.family);
        dir.write(c.file, "[UI]\nSettingsVersion = 1\n");
        REQUIRE(app::prepare_emu_input(c.family, dir.path).has_value());
        const auto pad = app::read_ini_section(dir.path / c.file, "Pad1");
        CHECK(pad.at("Type") == c.type);
        CHECK(pad.at("Cross") == "XInput-0/A");
        CHECK(pad.at("LUp") == "XInput-0/-LeftY");
        const auto sources = app::read_ini_section(dir.path / c.file, "InputSources");
        CHECK(sources.at("XInput") == "true");
        CHECK(sources.at("SDL") == "false");
        CHECK(app::read_ini_section(dir.path / c.file, "UI").at("SettingsVersion") == "1");
        const auto keys = app::emu_keys(c.family, dir.path);
        CHECK(keys.menu == "ESCAPE");
        CHECK(keys.next_slot == c.next);
        CHECK(keys.prev_slot == c.prev);
        CHECK(keys.record == "CTRL+F12");
        CHECK_FALSE(keys.hold_fast_forward);
    }
}

TEST_CASE("6b-22: przypisania EmuStart przechodza na pada gracza, SDL i XInput", "[es_cli_app][fast]") {
    const es::cli::infra::GamePad sdl{false, 0, 0x054c, 0x0ce6, "Pad SDL", ""};
    const es::cli::infra::GamePad second{true, 1, 0, 0, "", ""};
    for (const auto& [family, rel, south] : {std::tuple{"pcsx2", "inis/PCSX2.ini", "SDL-0/FaceSouth"},
                                             std::tuple{"duckstation", "settings.ini", "SDL-0/A"}}) {
        INFO(family);
        const TempDir dir;
        const auto section = [&](const char* name) { return app::read_ini_section(dir.path / rel, name); };
        dir.write(rel, "[UI]\nSettingsVersion = 1\n");
        REQUIRE(app::prepare_emu_input(family, dir.path).has_value());
        REQUIRE(app::prepare_emu_input(family, dir.path, {sdl}).has_value());
        CHECK(section("Pad1").at("Cross") == south);
        CHECK(section("Pad1").at("L2") == "SDL-0/+LeftTrigger");
        CHECK(section("InputSources").at("SDL") == "true");
        CHECK(section("InputSources").at("XInput") == "false");
        REQUIRE(app::prepare_emu_input(family, dir.path, {second}).has_value());
        CHECK(section("Pad1").at("Cross") == "XInput-1/A");
        CHECK(section("InputSources").at("SDL") == "false");
        // Jeden przycisk zmieniony przez gracza: całe sterowanie jest jego.
        REQUIRE(app::write_ini_values(dir.path / rel, {{"Pad1|Cross", "XInput-1/B"}}).has_value());
        REQUIRE(app::prepare_emu_input(family, dir.path, {sdl}).has_value());
        CHECK(section("Pad1").at("Circle") == "XInput-1/B");
        CHECK(section("InputSources").at("XInput") == "true");
    }
    const TempDir dir;
    const auto device = [&] {
        return app::read_ini_section(dir.path / "User" / "Config" / "GCPadNew.ini", "GCPad1").at("Device");
    };
    REQUIRE(app::prepare_emu_input("dolphin", dir.path, {second}).has_value());
    CHECK(device() == "XInput/1/Gamepad");
    REQUIRE(app::prepare_emu_input("dolphin", dir.path, {sdl}).has_value());
    CHECK(device() == "SDL/0/Pad SDL");

    const auto env = app::pad_environment("pcsx2", {sdl});
    REQUIRE(env.size() == 1);
    CHECK(env[0].second == L"0x054c/0x0ce6");
    CHECK(app::pad_environment("pcsx2", {second}).empty());
    CHECK(app::pad_environment("retroarch", {sdl}).empty());
}

TEST_CASE("6b-22: gracz 1 zalezy od listy gracza, nie od kolejnosci podlaczania", "[es_cli_app][fast]") {
    namespace infra = es::cli::infra;
    // Trzy pady, w tym nieznany model; Windows numeruje XInput w kolejności podłączenia.
    const std::array<infra::GamePad, 3> models{{{true, 0, 0x045e, 0x0b12, "A", ""},
                                                {false, 0, 0x054c, 0x0ce6, "B", "aa-bb"},
                                                {true, 0, 0x1234, 0x5678, "C", ""}}};
    const std::array<std::string, 3> ids{"xinput:045e:0b12", "sdl:054c:0ce6:aa-bb", "xinput:1234:5678"};
    std::array<std::size_t, 3> wanted{0, 1, 2};
    do {
        std::array<std::size_t, 3> plugged{0, 1, 2};
        do {
            std::vector<infra::GamePad> pads;
            int slot = 0;
            for (const std::size_t i : plugged) {
                pads.push_back(models.at(i));
                if (pads.back().xinput) {
                    pads.back().slot = slot++;
                }
            }
            infra::identify_pads(pads);
            const auto players =
                infra::in_player_order(pads, {ids.at(wanted[0]), ids.at(wanted[1]), ids.at(wanted[2])});
            for (std::size_t i = 0; i < 3; ++i) {
                CHECK(players.at(i).name == models.at(wanted.at(i)).name);
            }
        } while (std::ranges::next_permutation(plugged).found);
    } while (std::ranges::next_permutation(wanted).found);

    std::vector<infra::GamePad> twins{{true, 2, 1, 1, "", ""}, {true, 0, 1, 1, "", ""}};
    infra::identify_pads(twins);
    CHECK(twins[0].slot == 0);
    CHECK(twins[0].id == "xinput:0001:0001");
    CHECK(twins[1].id == "xinput:0001:0001#2");
    CHECK(infra::in_player_order(twins, {twins[1].id}).front().slot == 2);
}

TEST_CASE("6b-22: drugi gracz dostaje pada i jest odpinany", "[es_cli_app][fast]") {
    using es::cli::infra::GamePad;
    const GamePad x0{true, 0, 1, 1, "X", ""};
    const GamePad x1{true, 1, 1, 2, "Y", ""};
    const GamePad sdl{false, 0, 0x054c, 0x0ce6, "S", ""};
    const GamePad other{false, 0, 0x057e, 0x2009, "O", ""};
    for (const auto& [family, rel] :
         {std::pair{"pcsx2", "inis/PCSX2.ini"}, std::pair{"duckstation", "settings.ini"}}) {
        INFO(family);
        const TempDir dir;
        const auto section = [&](const char* name) { return app::read_ini_section(dir.path / rel, name); };
        dir.write(rel, "[UI]\nSettingsVersion = 1\n");
        REQUIRE(app::prepare_emu_input(family, dir.path, {sdl, x1, x0}).has_value());
        CHECK(section("Pad1").at("L1") == "SDL-0/LeftShoulder");
        CHECK(section("Pad2").at("L1") == "XInput-1/LeftShoulder");
        CHECK(section("InputSources").at("SDL") == "true");
        CHECK(section("InputSources").at("XInput") == "true");
        REQUIRE(app::prepare_emu_input(family, dir.path, {x1}).has_value());
        CHECK(section("Pad1").at("L1") == "XInput-1/LeftShoulder");
        CHECK(section("Pad2").at("L1").empty());
        CHECK(section("Pad2").at("Type") == "None");
        CHECK(section("InputSources").at("SDL") == "false");
        // Własne sterowanie gracza 2 zostaje, a jego źródło nie jest wyłączane.
        REQUIRE(
            app::write_ini_values(dir.path / rel, {{"Pad2|L1", "SDL-3/Back"}, {"InputSources|SDL", "true"}})
                .has_value());
        REQUIRE(app::prepare_emu_input(family, dir.path, {x0, x1}).has_value());
        CHECK(section("Pad1").at("L1") == "XInput-0/LeftShoulder");
        CHECK(section("Pad2").at("L1") == "SDL-3/Back");
        CHECK(section("InputSources").at("SDL") == "true");
    }
    const TempDir dir;
    const fs::path config = dir.path / "User" / "Config";
    const auto device = [&](const char* name) {
        return app::read_ini_section(config / "GCPadNew.ini", name).at("Device");
    };
    // Pad SDL innego modelu niż pierwszy jest pomijany, reszta przesuwa się o miejsce.
    REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x1, sdl, other, x0}).has_value());
    CHECK(device("GCPad1") == "XInput/1/Gamepad");
    CHECK(device("GCPad2") == "SDL/0/S");
    CHECK(device("GCPad3") == "XInput/0/Gamepad");
    CHECK(app::read_ini_section(config / "Dolphin.ini", "Core").at("SIDevice2") == "6");
    REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
    CHECK(device("GCPad1") == "XInput/0/Gamepad");
    CHECK(device("GCPad2").empty());
    CHECK(app::read_ini_section(config / "Dolphin.ini", "Core").at("SIDevice1") == "0");
}

TEST_CASE("6b-22: porty RetroArcha wedlug kolejnosci graczy", "[es_cli_app][fast]") {
    using es::cli::infra::GamePad;
    const TempDir dir;
    dir.write("autoconfig/dinput/inny.cfg",
              "input_vendor_id = \"1\"\ninput_product_id = \"3302\"\ninput_x_btn = \"9\"\n");
    dir.write("autoconfig/dinput/ps5.cfg",
              "input_vendor_id = \"1356\"\ninput_product_id = \"3302\"\ninput_select_btn = "
              "\"8\"\ninput_x_btn = \"3\"\n");
    const std::map<std::string, std::string> policy{{"input_enable_hotkey_btn", "7"},
                                                    {"input_save_state_btn", "3"},
                                                    {"input_screenshot_btn", "9"},
                                                    {"input_state_slot_increase_btn", "h0down"},
                                                    {"savestate_auto_index", "true"}};
    const GamePad xbox{true, 0, 0x045e, 0x0b12, "", ""};
    const GamePad receiver{true, 1, 0x3537, 0x1010, "", ""};
    const GamePad ps5{false, 0, 0x054c, 0x0ce6, "", ""};
    // Odbiornik ma na liście trzy wpisy i jednego pada.
    es::cli::infra::GameControllers all{
        {{0x045e, 0x0b12}, {0x054c, 0x0ce6}, {0x3537, 0x1010}, {0x3537, 0x1010}, {0x3537, 0x1010}},
        {{0x045e, 0x0b12}, {0x3537, 0x1010}}};
    auto out = app::retroarch_pads(dir.path, {receiver, xbox, ps5}, all, policy);
    CHECK(out.at("input_player1_joypad_index") == "2");
    CHECK(out.at("input_player2_joypad_index") == "0");
    CHECK(out.at("input_player3_joypad_index") == "1");
    CHECK(out.at("input_player4_joypad_index") == "5");  // za listą, nie atrapa odbiornika
    CHECK(out.size() == 4);

    out = app::retroarch_pads(dir.path, {ps5, xbox}, all, policy);
    CHECK(out.at("input_player1_joypad_index") == "1");
    CHECK(out.at("input_player2_joypad_index") == "0");
    CHECK(out.at("input_enable_hotkey_btn") == "8");
    CHECK(out.at("input_save_state_btn") == "3");
    CHECK(out.at("input_screenshot_btn") == "nul");  // profil go nie zna
    CHECK_FALSE(out.contains("input_state_slot_increase_btn"));

    all.dinput = {{0x3537, 0x1010}, {0x054c, 0x0ce6}};  // odbiornik bez pada: sterownik „dinput”
    out = app::retroarch_pads(dir.path, {ps5}, all, policy);
    CHECK(out.at("input_player1_joypad_index") == "1");
    CHECK(app::retroarch_pads(dir.path, {}, all, policy).empty());
}

TEST_CASE("6b-21: przypisania gracza zostaja", "[es_cli_app][fast]") {
    const TempDir dir;
    const fs::path file = dir.path / "inis" / "PCSX2.ini";
    dir.write("inis/PCSX2.ini",
              "[InputSources]\nSDL = true\n[Pad1]\nCross = SDL-0/FaceSouth\n[Hotkeys]\nOpenPauseMenu = "
              "Keyboard/Control & Keyboard/P\nScreenshot = SDL-0/Guide\n");
    REQUIRE(app::prepare_emu_input("pcsx2", dir.path).has_value());
    const auto pad = app::read_ini_section(file, "Pad1");
    CHECK(pad.size() == 1);
    CHECK(app::read_ini_section(file, "InputSources").at("SDL") == "true");
    CHECK(app::read_ini_section(file, "Hotkeys").at("Screenshot") == "SDL-0/Guide");
    const auto keys = app::emu_keys("pcsx2", dir.path);
    CHECK(keys.menu == "CTRL+P");
    CHECK(keys.save == "F1");
}

TEST_CASE("8-47: pilot Wii dziala na padzie, a wlasne sterowanie zostaje", "[es_cli_app][fast]") {
    using es::cli::infra::GamePad;
    const TempDir dir;
    const fs::path file = dir.path / "User" / "Config" / "WiimoteNew.ini";
    const auto mote = [&](const char* name) { return app::read_ini_section(file, name); };
    const GamePad x0{true, 0, 0, 0, "", ""};
    const GamePad x1{true, 1, 0, 0, "", ""};
    // Plik, który Dolphin zapisał sam przy pierwszym uruchomieniu.
    const std::string untouched =
        "[Wiimote1]\nDevice = DInput/0/Keyboard Mouse\nButtons/A = `Click 0`\nButtons/B = `Click 1`\n"
        "Buttons/1 = `1`\nButtons/2 = `2`\nButtons/- = Q\nButtons/+ = E\nD-Pad/Up = UP\nD-Pad/Down = DOWN\n"
        "D-Pad/Left = LEFT\nD-Pad/Right = RIGHT\nIR/Up = `Cursor Y-`\nExtension = Nunchuk\n"
        "Nunchuk/Buttons/C = LCONTROL\nNunchuk/Buttons/Z = LSHIFT\nNunchuk/Stick/Up = W\n"
        "Nunchuk/Stick/Left = A\nShake/X = `Click 2`\n[Wiimote2]\nDevice = DInput/0/Keyboard Mouse\n";
    SECTION("pierwsze uruchomienie") {
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
        CHECK(mote("Wiimote1").at("Device") == "XInput/0/Gamepad");
        CHECK(mote("Wiimote1").at("Source") == "1");
        CHECK(mote("Wiimote2").empty());
    }
    SECTION("ustawienia domyslne Dolphina") {
        dir.write("User/Config/WiimoteNew.ini", untouched);
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x1, x0}).has_value());
        CHECK(mote("Wiimote1").at("Device") == "XInput/1/Gamepad");
        CHECK(mote("Wiimote1").at("Buttons/A") == "`Button A`");
        CHECK(mote("Wiimote1").at("Nunchuk/Stick/Up") == "`Left Y+`");
        CHECK(mote("Wiimote2").at("Device") == "XInput/0/Gamepad");
        CHECK(mote("Wiimote2").at("Source") == "1");
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
        CHECK(mote("Wiimote1").at("Device") == "XInput/0/Gamepad");
        CHECK(mote("Wiimote2").at("Source") == "0");
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0, x1}).has_value());
        CHECK(mote("Wiimote2").at("Device") == "XInput/1/Gamepad");
    }
    SECTION("pad wraca po grze bez pada") {
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
        for (const char* pads : {"GCPadNew.ini", "WiimoteNew.ini"}) {
            const std::string one = std::string(pads) == "GCPadNew.ini" ? "GCPad1" : "Wiimote1";
            const fs::path ini = file.parent_path() / pads;
            REQUIRE(app::write_ini_values(ini, {{one + "|Device", ""}}).has_value());
            REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x1}).has_value());
            CHECK(app::read_ini_section(ini, one).at("Device") == "XInput/1/Gamepad");
        }
    }
    SECTION("jeden klawisz zmieniony przez gracza") {
        dir.write("User/Config/WiimoteNew.ini", untouched);
        REQUIRE(app::write_ini_values(file, {{"Wiimote1|Buttons/1", "Z"}}).has_value());
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
        CHECK(mote("Wiimote1").at("Buttons/A") == "`Click 0`");
    }
    SECTION("prawdziwy pilot Wii") {
        dir.write("User/Config/WiimoteNew.ini", untouched);
        REQUIRE(app::write_ini_values(file, {{"Wiimote1|Source", "2"}}).has_value());
        REQUIRE(app::prepare_emu_input("dolphin", dir.path, {x0}).has_value());
        CHECK(mote("Wiimote1").at("Device") == "DInput/0/Keyboard Mouse");
    }
}

TEST_CASE("6b-21: Dolphin ma pada, a Select nalezy do EmuStart", "[es_cli_app][fast]") {
    const TempDir dir;
    const fs::path config = dir.path / "User" / "Config";
    SECTION("pierwsze uruchomienie") {
        REQUIRE(app::prepare_emu_input("dolphin", dir.path).has_value());
        const auto pad = app::read_ini_section(config / "GCPadNew.ini", "GCPad1");
        CHECK(pad.at("Device") == "XInput/0/Gamepad");
        CHECK(pad.at("Main Stick/Up") == "`Left Y+`");
        const auto hot = app::read_ini_section(config / "Hotkeys.ini", "Hotkeys");
        CHECK(hot.at("General/Stop") == "`DInput/0/Keyboard Mouse:ESCAPE`");
        CHECK(hot.at("Save State/Save to Selected Slot") ==
              "@(`DInput/0/Keyboard Mouse:Ctrl`+`DInput/0/Keyboard Mouse:F12`)");
        const auto keys = app::emu_keys("dolphin", dir.path);
        CHECK(keys.menu.empty());  // menu EmuStart
        CHECK(keys.next_slot == "CTRL+F11");
        CHECK(keys.save == "CTRL+F12");
        CHECK(keys.pause == "F10");
        CHECK(keys.hold_fast_forward);
    }
    SECTION("skroty gracza na padzie") {
        dir.write("User/Config/GCPadNew.ini", "[GCPad1]\nDevice = SDL/0/Pad\n");
        dir.write("User/Config/Hotkeys.ini",
                  "[Hotkeys]\nDevice = XInput/0/Gamepad\nGeneral/Toggle Pause = `Guide`\n"
                  "Other State Hotkeys/Increase Selected State Slot = @(`Back`+`Shoulder R`)\n"
                  "General/Exit = @(`Back`+`Start`)\nGeneral/Reset = `DInput/0/Keyboard Mouse:F9`\n");
        REQUIRE(app::prepare_emu_input("dolphin", dir.path).has_value());
        CHECK(app::read_ini_section(config / "GCPadNew.ini", "GCPad1").size() == 1);
        const auto hot = app::read_ini_section(config / "Hotkeys.ini", "Hotkeys");
        CHECK(hot.at("Device") == "XInput/0/Gamepad");
        CHECK(hot.at("General/Toggle Pause") == "`Guide` | `DInput/0/Keyboard Mouse:F10`");
        CHECK(hot.at("Other State Hotkeys/Increase Selected State Slot") ==
              "@(`DInput/0/Keyboard Mouse:Ctrl`+`DInput/0/Keyboard Mouse:F11`)");
        CHECK(hot.at("General/Exit") == "@(`Back`+`Start`)");
        CHECK_FALSE(hot.contains("General/Take Screenshot"));  // F9 gracza robi co innego
        const auto keys = app::emu_keys("dolphin", dir.path);
        CHECK(keys.pause == "F10");
        CHECK(keys.screenshot.empty());
    }
    // Drugie przygotowanie niczego nie zmienia.
    const auto before = app::read_ini_section(config / "Hotkeys.ini", "Hotkeys");
    REQUIRE(app::prepare_emu_input("dolphin", dir.path).has_value());
    CHECK(app::read_ini_section(config / "Hotkeys.ini", "Hotkeys") == before);
}

TEST_CASE("6b-21: PPSSPP bez wlasnego pliku sterowania zostaje bez zmian", "[es_cli_app][fast]") {
    const TempDir dir;
    const fs::path rel = "memstick/PSP/SYSTEM/controls.ini";
    REQUIRE(app::prepare_emu_input("ppsspp", dir.path).has_value());
    CHECK_FALSE(fs::exists(dir.path / rel));
    CHECK(app::emu_keys("ppsspp", dir.path).menu == "ESCAPE");
    CHECK(app::emu_keys("ppsspp", dir.path).native_home);
    CHECK(app::default_emu_args_template("ppsspp") == "--fullscreen --pause-menu-exit");
    dir.write(rel, "[ControlMapping]\nSave State = 10-190,1-113:1-131\nNext Slot = 1-x\n");
    REQUIRE(app::prepare_emu_input("ppsspp", dir.path).has_value());
    const auto keys = app::emu_keys("ppsspp", dir.path);
    CHECK(keys.save == "CTRL+F1");
    CHECK(keys.next_slot == "F3");
    CHECK(keys.prev_slot == "CTRL+F10");
    CHECK_FALSE(keys.native_home);  // gracz odpiął Home: menu otwiera Esc
}

TEST_CASE("8-5: Home w PPSSPP obsluguje emulator, dla kazdego pada XInput", "[es_cli_app][fast]") {
    const TempDir dir;
    const fs::path rel = "memstick/PSP/SYSTEM/controls.ini";
    const auto pause = [&] { return app::read_ini_section(dir.path / rel, "ControlMapping").at("Pause"); };
    dir.write(rel, "[ControlMapping]\nPause = 1-111,20-4034,20-3,10-109\n");
    REQUIRE(app::prepare_emu_input("ppsspp", dir.path).has_value());
    CHECK(pause() == "1-111,20-4034,20-3,10-109,21-3,22-3,23-3");
    REQUIRE(app::prepare_emu_input("ppsspp", dir.path).has_value());
    CHECK(pause() == "1-111,20-4034,20-3,10-109,21-3,22-3,23-3");  // drugi raz bez zmian
    CHECK(app::emu_keys("ppsspp", dir.path).native_home);
    dir.write(rel, "[ControlMapping]\nPause = 1-111,20-30\n");  // 20-30 to inny przycisk
    REQUIRE(app::prepare_emu_input("ppsspp", dir.path).has_value());
    CHECK(pause() == "1-111,20-30");
    CHECK_FALSE(app::emu_keys("ppsspp", dir.path).native_home);
    for (const std::string_view other : {"pcsx2", "duckstation", "dolphin", "retroarch", "mgba"}) {
        CHECK_FALSE(app::emu_keys(other, dir.path).native_home);
    }
}

TEST_CASE("8-78: skroty pada w pozostalych emulatorach", "[es_cli_app][fast]") {
    const TempDir dir;
    const auto write = [&](const char* name, const std::string& text) {
        std::filesystem::create_directories((dir.path / name).parent_path());
        std::ofstream(dir.path / name, std::ios::binary) << text;
    };
    // Każdy klawisz da się wysłać.
    for (const char* family : {"ares", "melonds", "flycast", "mgba", "snes9x", "mame", "azahar", "eden",
                               "citron", "rpcs3", "xemu", "shadps4", "cemu", "xenia"}) {
        REQUIRE(app::prepare_emu_input(family, dir.path).has_value());
        const auto k = app::emu_keys(family, dir.path);
        INFO(family);
        CHECK(k.save.empty() == k.load.empty());
        CHECK_FALSE((k.screenshot.empty() && k.save.empty()));
        for (const std::string& combo :
             {k.pause, k.next_slot, k.prev_slot, k.save, k.load, k.screenshot, k.record, k.fast_forward}) {
            for (const auto part : std::views::split(combo, '+')) {
                CHECK(es::cli::infra::known_key(std::string_view(part)));
            }
        }
    }

    auto args = app::ares_hotkey_args(dir.path);
    CHECK(args.size() == 14);
    CHECK(std::ranges::contains(args, "Hotkey/SaveState=0x1/0/2"));
    write("settings.bml",
          "Input\n  Driver: Raw\nHotkey\n  SaveState: 0x1/0/7;;\n  LoadState: 0x1/0/4;;\n"
          "  PauseEmulation\n  QuitEmulator: ;;\nPaths\n  SaveState: x\n");
    args = app::ares_hotkey_args(dir.path);
    CHECK(args.size() == 10);                             // dwa ustawione zostają
    CHECK(app::emu_keys("ares", dir.path).save.empty());  // klawisz gracza, nie nasz
    CHECK(app::emu_keys("ares", dir.path).load == "F4");

    CHECK(app::melonds_hotkeys(dir.path).at("HK_Pause") == "16777273");
    write("melonDS.toml", "[Instance0.Keyboard]\nHK_Pause = 80\nHK_FastForward = -1\n");
    CHECK_FALSE(app::melonds_hotkeys(dir.path).contains("HK_Pause"));
    CHECK(app::melonds_hotkeys(dir.path).contains("HK_FastForward"));
    CHECK(app::emu_keys("melonds", dir.path).pause.empty());

    CHECK(app::emu_keys("flycast", dir.path).load == "F4");
    write("mappings/SDL_Keyboard.cfg", "[digital]\nbind0 = 62:btn_quick_save\nbind1 = 4:btn_jump_state\n");
    REQUIRE(app::prepare_emu_input("flycast", dir.path).has_value());
    CHECK(app::emu_keys("flycast", dir.path).save == "F5");
    CHECK(app::emu_keys("flycast", dir.path).load.empty());
}

TEST_CASE("6b-21b: Home otwiera menu bez Select", "[es_cli_app][fast]") {
    app::ShortcutReader pad;
    const auto t = app::ShortcutReader::Clock::now();
    CHECK(pad.update(es::cli::infra::kPadHome, t) == app::PadShortcut::menu);
    CHECK_FALSE(pad.update(es::cli::infra::kPadHome, t).has_value());  // przytrzymanie = raz
    CHECK_FALSE(pad.update(0, t).has_value());
    CHECK(app::emu_keys("retroarch", {}).retroarch);
    CHECK(app::emu_keys("xenia", {}).screenshot == "F12");
    CHECK(app::emu_keys("xenia", {}).menu.empty());
    // 8-69: „Zapisz i wyjdź” tylko tam, gdzie stan da się potem wczytać przy starcie.
    CHECK(app::emu_keys("dolphin", "emu").states == std::filesystem::path("emu/User/StateSaves"));
    for (const char* other : {"xenia", "pcsx2", "duckstation", "ppsspp", "retroarch"}) {
        CHECK(app::emu_keys(other, {}).states.empty());
    }
    // RetroArch przyjmuje polecenia tylko z tego komputera.
    CHECK(app::default_emu_policy("retroarch").at("network_cmd_bind_address") == "127.0.0.1");
}

TEST_CASE("6b-21: Select z przyciskiem i wybor slotu przez 3 sekundy", "[es_cli_app][fast]") {
    using S = app::PadShortcut;
    app::ShortcutReader pad;
    const auto t = app::ShortcutReader::Clock::now();
    const auto at = [&](int buttons, std::chrono::milliseconds when) {
        return pad.update(static_cast<std::uint16_t>(buttons), t + when);
    };
    CHECK_FALSE(at(XINPUT_GAMEPAD_A, 0ms).has_value());  // bez Select to przycisk gry
    CHECK_FALSE(at(0, 10ms).has_value());
    CHECK_FALSE(at(XINPUT_GAMEPAD_BACK, 20ms).has_value());
    CHECK_FALSE(at(XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_A, 30ms).has_value());  // menu to Home
    CHECK(at(XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_X, 40ms) == S::save_here);
    CHECK_FALSE(at(XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_X, 45ms).has_value());  // przytrzymanie = raz
    CHECK_FALSE(at(XINPUT_GAMEPAD_BACK, 50ms).has_value());
    CHECK(at(XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_DPAD_DOWN, 60ms) == S::slot_down);
    CHECK_FALSE(at(0, 70ms).has_value());
    CHECK(at(XINPUT_GAMEPAD_A, 1000ms) == S::load_here);
    CHECK_FALSE(at(0, 1010ms).has_value());
    CHECK_FALSE(at(XINPUT_GAMEPAD_A, 1020ms).has_value());  // wybór zużyty
    CHECK(at(XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_DPAD_UP, 1100ms) == S::slot_up);
    CHECK_FALSE(at(0, 1110ms).has_value());
    CHECK_FALSE(at(XINPUT_GAMEPAD_Y, 4200ms).has_value());  // po 3 s
}
