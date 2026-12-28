// Ustawienia emulatora na czas gry (6b-12): cofnięcie po grze i po awarii, sesja RetroArcha, pierwszy start.
#include "es/cli/app/emu_input.hpp"
#include "es/cli/app/emu_launcher.hpp"
#include "es/cli/app/emu_session.hpp"
#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <algorithm>
#include <fstream>
#include <iterator>

using namespace es::cli::app;
namespace fs = std::filesystem;

namespace {

struct Temp {
    fs::path path = fs::temp_directory_path() / ("es_ses_" + std::to_string(GetCurrentProcessId()));
    Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    Temp(const Temp&) = delete;
    Temp& operator=(const Temp&) = delete;
};

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

EmuLaunchRequest request(const fs::path& root, const std::string& exe) {
    EmuLaunchRequest r;
    r.game_id = "emu:psx:0123456789abcdef";
    r.variant_id = 7;
    r.emulator_exe = root / "emu" / exe;
    r.rom_path = root / "Gra.chd";
    r.save_dir = root / "zapisy";
    r.state_dir = root / "zapisy" / "states";
    r.bios_dir = root / "bios";
    r.config_dir = root / "praca";
    fs::create_directories(root / "emu");
    return r;
}

}  // namespace

TEST_CASE("6b-12: klucze ini, reszta pliku bez zmian", "[fast][client]") {
    const Temp t;
    const fs::path ini = t.path / "a.ini";
    write(ini,
          "wolny = 1\r\n; komentarz = x\r\n[A]\r\nk = stare\r\nk = drugie\r\ninny=2\r\n\r\n[B]\r\nk = b\r\n");
    REQUIRE(write_ini_values(ini, {{"A|k", "nowe"},
                                   {"A|dodany", "3"},
                                   {"B|k", std::nullopt},
                                   {"C|x", "y"},
                                   {"wolny", "2"},
                                   {"nowy", "z"}})
                .has_value());
    CHECK(read(ini) ==
          "wolny = 2\n; komentarz = x\nnowy = z\n[A]\nk = nowe\ninny=2\n\ndodany = 3\n[B]\n[C]\nx = y\n");
    const auto got = read_ini_values(ini, {{"A|k", {}}, {"B|k", {}}, {"nowy", {}}});
    REQUIRE(got.has_value());
    CHECK(got->at("A|k") == std::optional<std::string>("nowe"));
    CHECK_FALSE(got->at("B|k").has_value());
    CHECK(got->at("nowy") == std::optional<std::string>("z"));
}

TEST_CASE("6b-12: ustawienia wracaja po grze i po awarii", "[fast][client]") {
    const Temp t;
    const fs::path ini = t.path / "emulators" / "x" / "settings.ini";
    const fs::path journal = t.path / "data" / "sessions" / "emulator.json";
    write(ini, "[Folders]\nSaveStates = moje\n");
    const IniValues first{{"Folders|SaveStates", "gra1"}, {"MemoryCards|Directory", "karty1"}};

    REQUIRE(begin_emu_session(t.path, {{ini, first}}).has_value());
    CHECK(read(ini).contains("SaveStates = gra1"));
    CHECK(fs::exists(journal));
    // Awaria: następna gra zaczyna od przywrócenia, więc zapamiętuje wartości gracza, nie poprzedniej sesji.
    REQUIRE(begin_emu_session(t.path, {{ini, {{"Folders|SaveStates", "gra2"}}}}).has_value());
    CHECK_FALSE(read(ini).contains("karty1"));
    REQUIRE(end_emu_session(t.path).has_value());
    CHECK(read(ini).contains("SaveStates = moje"));
    CHECK_FALSE(fs::exists(journal));
    REQUIRE(end_emu_session(t.path).has_value());

    write(journal, "[{\"ini\":\"emul");  // urwany zapis dziennika
    REQUIRE(end_emu_session(t.path).has_value());
    CHECK_FALSE(fs::exists(journal));
    write(journal, R"([{"ini":"../obcy.ini","old":{"A|k":"v"}}])");
    CHECK_FALSE(end_emu_session(t.path).has_value());
    CHECK_FALSE(fs::exists(t.path.parent_path() / "obcy.ini"));
}

TEST_CASE("6b-12: zmiany gracza w menu RetroArcha zostaja, ustawienia sesji nie", "[fast][client]") {
    const Temp t;
    auto req = request(t.path, "retroarch.exe");
    req.core_dll = t.path / "rdzenie" / "flycast_libretro.dll";
    req.keyboard = true;
    write(t.path / "emu" / "retroarch.cfg",
          "video_smooth = \"false\"\nsavefile_directory = \":\\saves\"\nstate_slot = \"0\"\n");
    const auto spec = prepare_emu_launch(req);
    REQUIRE(spec.has_value());
    REQUIRE(spec->args.size() == 8);
    CHECK(spec->args[1] == "--config");
    const fs::path session = es::common::path_of(spec->args[2]);
    CHECK(read(spec->append_cfg).contains("input_player1_select = \"nul\""));
    CHECK(read(t.path / "emu" / "retroarch-core-options.cfg")
              .contains("reicast_per_content_vmus = \"VMU A1\""));

    // RetroArch przy wyjściu zapisuje całą konfigurację sesji.
    REQUIRE(
        write_ini_values(session, {{"video_smooth", "\"true\""},
                                   {"savefile_directory", "\"" + es::common::utf8_of(req.save_dir) + "\""},
                                   {"input_player1_select", "\"nul\""},
                                   {"state_slot", "\"4\""},
                                   {"cheevos_token", "\"tajne\""},
                                   {"nowy_klucz", "\"1\""}})
            .has_value());
    REQUIRE(end_retroarch_session(t.path / "emu", req.config_dir, spec->append_cfg).has_value());
    const std::string cfg = read(t.path / "emu" / "retroarch.cfg");
    CHECK(cfg.contains("video_smooth = \"true\""));
    CHECK(cfg.contains("nowy_klucz = \"1\""));
    CHECK(cfg.contains("savefile_directory = \":\\saves\""));
    CHECK(cfg.contains("state_slot = \"0\""));
    CHECK_FALSE(cfg.contains("input_player1_select"));
    CHECK_FALSE(cfg.contains("cheevos_token"));
    CHECK_FALSE(cfg.contains("rgui_config_directory"));
}

TEST_CASE("6b-12: pierwszy start bez kreatora, foldery zapisow tylko na czas gry", "[fast][client]") {
    const Temp t;
    auto req = request(t.path, "pcsx2-qt.exe");
    write(t.path / "bios" / "pcsx2" / "bios" / "b.bin", "2");
    write(t.path / "bios" / "pcsx2" / "bios" / "a.bin", "1");
    auto spec = prepare_emu_launch(req);
    REQUIRE(spec.has_value());
    const fs::path ini = t.path / "emu" / "inis" / "PCSX2.ini";
    REQUIRE(spec->session.contains(ini));
    CHECK(spec->session.at(ini).at("Folders|MemoryCards") == es::common::utf8_of(req.save_dir));
    std::string text = read(ini);
    CHECK(text.contains("SetupWizardIncomplete = false"));
    CHECK(text.contains("SettingsVersion = 1"));
    CHECK(text.contains("BIOS = a.bin"));
    CHECK_FALSE(text.contains("MemoryCards"));
    CHECK(fs::exists(t.path / "emu" / "portable.ini"));

    // Wybór gracza zostaje.
    REQUIRE(write_ini_values(ini, {{"Filenames|BIOS", "b.bin"}, {"UI|SettingsVersion", "5"}}).has_value());
    REQUIRE(prepare_emu_launch(req).has_value());
    text = read(ini);
    CHECK(text.contains("BIOS = b.bin"));
    CHECK(text.contains("SettingsVersion = 5"));

    spec = prepare_emu_launch(request(t.path, "Dolphin.exe"));
    REQUIRE(spec.has_value());
    CHECK(spec->session.empty());
    CHECK(spec->save_path == t.path / "emu" / "User");
    CHECK(read(t.path / "emu" / "User" / "Config" / "Dolphin.ini").contains("PermissionAsked = True"));
    REQUIRE(prepare_emu_launch(request(t.path, "azahar.exe")).has_value());
    CHECK(fs::is_directory(t.path / "emu" / "user"));
}

TEST_CASE("6c-4: zapisy nie trafiaja obok gry", "[fast][client]") {
    const Temp t;
    const auto slashed = [](const fs::path& p) {
        std::string out = es::common::utf8_of(p);
        std::ranges::replace(out, '\\', '/');
        return out;
    };
    auto req = request(t.path, "mGBA.exe");
    auto spec = prepare_emu_launch(req);
    REQUIRE(spec.has_value());
    CHECK(std::ranges::contains(spec->args, "savegamePath=" + slashed(req.save_dir)));
    CHECK(std::ranges::contains(spec->args, "savestatePath=" + slashed(req.state_dir)));
    CHECK(std::ranges::contains(spec->args, "-f"));  // zwykłe argumenty zostają
    CHECK(spec->save_path == req.save_dir);

    spec = prepare_emu_launch(request(t.path, "ares.exe"));
    REQUIRE(spec.has_value());
    CHECK(std::ranges::contains(spec->args, "Paths/Saves=" + slashed(req.save_dir) + "/"));

    // Pozostałe dwa mają foldery w pliku ustawień, tylko na czas gry.
    spec = prepare_emu_launch(request(t.path, "melonDS.exe"));
    REQUIRE(spec.has_value());
    CHECK(spec->session.at(t.path / "emu" / "melonDS.toml").at("Instance0|SaveFilePath") ==
          "\"" + slashed(req.save_dir) + "\"");
    // 8-80: skróty zostają po grze, więc klawisz zmieniony w emulatorze nie jest cofany.
    CHECK(spec->session.at(t.path / "emu" / "melonDS.toml").size() == 2);
    CHECK_FALSE(melonds_hotkeys(t.path / "emu").contains("HK_Pause"));
    spec = prepare_emu_launch(request(t.path, "snes9x-x64.exe"));
    REQUIRE(spec.has_value());
    CHECK(spec->session.at(t.path / "emu" / "snes9x.conf").at("Settings\\Win\\Files|Dir:SRAM") ==
          es::common::utf8_of(req.save_dir));
}

TEST_CASE("6b-12: nadpisany szybki zapis wraca, nowy dostaje wolny numer", "[fast][client]") {
    const Temp t;
    const fs::path d = t.path / "states";
    write(d / "Gra.state", "zero");
    write(d / "Gra.state4", "cztery");
    write(d / "Gra.state5", "piec");
    write(d / "Gra.state5.png", "obraz5");
    write(d / "Gra.state.auto", "auto");
    REQUIRE(guard_states(d).has_value());

    // Po wczytaniu stanu 4 RetroArch zapisał na istniejący 5; gracz usunął 0, autozapis nadpisuje się zawsze.
    write(d / "Gra.state5", "nowy zapis");
    write(d / "Gra.state5.png", "nowy obraz");
    write(d / "Gra.state.auto", "auto2");
    fs::remove(d / "Gra.state");
    SECTION("po grze") {
        REQUIRE(release_states(d).has_value());
    }
    SECTION("po awarii, przy nastepnym starcie") {
        REQUIRE(guard_states(d).has_value());
        REQUIRE(release_states(d).has_value());
    }
    CHECK(read(d / "Gra.state4") == "cztery");
    CHECK(read(d / "Gra.state5") == "piec");
    CHECK(read(d / "Gra.state5.png") == "obraz5");
    CHECK(read(d / "Gra.state6") == "nowy zapis");
    CHECK(read(d / "Gra.state6.png") == "nowy obraz");
    CHECK(read(d / "Gra.state.auto") == "auto2");
    CHECK_FALSE(fs::exists(d / "Gra.state"));
    CHECK_FALSE(fs::exists(d / ".przed-gra"));
}
