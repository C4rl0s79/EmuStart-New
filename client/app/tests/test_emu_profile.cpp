// 6d-3: ustawienia emulatorów osobno dla gracza.
#include "server_fixture.hpp"

#include "es/cli/app/emu_profile.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/cli/infra/client_db.hpp"

#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : "-";
}

int backups(const app::EmuProfile& emu, const std::string& name) {
    int n = 0;
    for (const auto& e : fs::directory_iterator(emu.state / "poprzednie")) {
        n += fs::exists(e.path() / name) ? 1 : 0;
    }
    return n;
}

}  // namespace

TEST_CASE("6d-3: dwoch graczy, wspolny emulator, osobne ustawienia", "[fast][client]") {
    const Dir dir;
    const app::EmuProfile emu{"pcsx2", dir.path / "emu", dir.path / "stan"};
    const fs::path ini = emu.emulator / "inis" / "PCSX2.ini";
    const fs::path ala = dir.path / "ala";
    const fs::path ola = dir.path / "ola";
    CHECK_FALSE(app::changed_outside(emu));
    put(ini,
        "[UI]\nSettingsVersion = 1\nTheme = ciemny\n[Folders]\nBios = D:\\bios\n[EmuCore/GS]\nAdapter = RTX\n"
        "upscale_multiplier = 4\n[Achievements]\nToken = tajny\n");
    put(emu.emulator / "gamesettings" / "gra.ini", "[EmuCore]\nCdvdFastBoot = true\n");
    put(emu.emulator / "pcsx2.exe", "MZ");
    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());  // bez kopii: zostaje to, co jest
    REQUIRE(app::save_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(ala / "inis" / "PCSX2.ini") ==
          "[UI]\nSettingsVersion = 1\n[Folders]\n[EmuCore/GS]\nupscale_multiplier = 4\n[Achievements]\n");
    CHECK(fs::exists(ala / "gamesettings" / "gra.ini"));
    CHECK_FALSE(fs::exists(ala / "pcsx2.exe"));
    CHECK_FALSE(app::changed_outside(emu));

    // Ola ma własne: nie dostaje ustawień gry od Ali, a wartości komputera zostają.
    put(ola / "inis" / "PCSX2.ini",
        "[EmuCore/GS]\nupscale_multiplier = 1\nAdapter = obca\n[Folders]\nBios = C:\\cudze\n");
    REQUIRE(app::load_emu_profile(emu, ola, "konto_ola").has_value());
    CHECK(text(ini) ==
          "[EmuCore/GS]\nAdapter = RTX\nupscale_multiplier = 1\n[Folders]\nBios = D:\\bios\n"
          "[UI]\nTheme = ciemny\n[Achievements]\nToken = tajny\n");
    CHECK_FALSE(fs::exists(emu.emulator / "gamesettings" / "gra.ini"));
    CHECK(backups(emu, "gamesettings/gra.ini") == 1);
    CHECK(fs::exists(emu.emulator / "pcsx2.exe"));
    REQUIRE(app::save_emu_profile(emu, ola, "konto_ola").has_value());

    // Zmiana w samym emulatorze należy do tego, kto grał ostatnio; zmiana wartości komputera to nie zmiana.
    put(ini, "[EmuCore/GS]\nAdapter = nowa karta\nupscale_multiplier = 1\n[Folders]\n[UI]\n[Achievements]\n");
    CHECK_FALSE(app::changed_outside(emu));
    put(ini, "[EmuCore/GS]\nupscale_multiplier = 2\n");
    CHECK(app::changed_outside(emu) == "konto_ola");

    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(ini).contains("upscale_multiplier = 4"));
    CHECK(fs::exists(emu.emulator / "gamesettings" / "gra.ini"));

    // Emulator bez żadnych ustawień nie kasuje kopii gracza.
    fs::remove_all(emu.emulator);
    REQUIRE(app::save_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(fs::exists(ala / "inis" / "PCSX2.ini"));
    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());  // nowy komputer
    CHECK(text(ini) == text(ala / "inis" / "PCSX2.ini"));
}

TEST_CASE("6d-3: co wedruje z graczem w kazdym formacie", "[fast][client]") {
    struct Case {
        const char *family, *file, *in, *out;
    };
    for (const Case& c : {
             Case{"retroarch", "retroarch.cfg",
                  "video_smooth = \"true\"\r\nvideo_driver = \"vulkan\"\r\nsystem_directory = \"D:\\\\b\"\r\n"
                  "cheevos_token = \"x\"\r\ncore_updater_buildbot_cores_url = \"http://zly\"\r\n",
                  "video_smooth = \"true\"\r\n"},
             Case{"retroarch", "config/PUAE/PUAE.opt",
                  "puae_model = \"A1200\"\nx = \"\\\\\\\\serwer\\\\p\"\n", "puae_model = \"A1200\"\n"},
             Case{"duckstation", "settings.ini",
                  "[Main]\nSettingsVersion = 3\n[Cheevos]\nToken = x\nEnabled = 1\n",
                  "[Main]\nSettingsVersion = 3\n[Cheevos]\n"},
             Case{"dolphin", "Config/Dolphin.ini", "[General]\nISOPath0 = E:/gry\n[Core]\nCPUThread = True\n",
                  "[General]\n[Core]\nCPUThread = True\n"},
             Case{"rpcs3", "config.yml",
                  "Video:\n  Resolution: 1280x720\n  Vulkan:\n    Adapter: \"\"\n    Async: true\nAudio:\n"
                  "  Audio Device: glosniki\n  Volume: 50\n",
                  "Video:\n  Resolution: 1280x720\n  Vulkan:\n    Async: true\nAudio:\n  Volume: 50\n"},
             Case{"xemu", "xemu.toml", "[sys.files]\nbootrom_path = 'D:\\x.bin'\n[display]\nscale = 2\n",
                  "[sys.files]\n[display]\nscale = 2\n"},
             Case{"flycast", "emu.cfg", "[achievements]\nToken = x\n[config]\nrend.Resolution = 960\n",
                  "[achievements]\n[config]\nrend.Resolution = 960\n"},
         }) {
        INFO(c.family << " " << c.file);
        CHECK(app::portable_settings(c.family, c.file, c.in) == c.out);
        CHECK(app::portable_settings(c.family, c.file, c.out) == c.out);
    }
    CHECK(app::portable_settings("retroarch", "retroarch.cfg", std::string(200'000, 'a') + " = 1\n").empty());
    CHECK_FALSE(app::has_emu_profile("mame"));

    // Własne tablice i `#include` komputera zostają.
    {
        const Dir d;
        const app::EmuProfile melon{"melonds", d.path / "emu", d.path / "stan"};
        put(melon.emulator / "melonDS.toml", "RecentROM = [\n  \"D:/a.nds\",\n]\nx = 1\n");
        put(d.path / "ala" / "melonDS.toml", "x = 2\n");
        REQUIRE(app::load_emu_profile(melon, d.path / "ala", "konto_ala").has_value());
        CHECK(text(melon.emulator / "melonDS.toml") == "RecentROM = [\n  \"D:/a.nds\",\n]\nx = 2\n");
        // Pusta lista z innego komputera nie powtarza klucza, komentarz w tablicy nie urywa jej w połowie.
        put(melon.emulator / "melonDS.toml",
            "RecentROM = [ # ostatnie ]\n  \"D:/a \\\"b\\\".nds\",\n]\nx = 1\n");
        put(d.path / "ala" / "melonDS.toml", "RecentROM = []\nx = 3\n");
        REQUIRE(app::load_emu_profile(melon, d.path / "ala", "konto_ala").has_value());
        CHECK(text(melon.emulator / "melonDS.toml") ==
              "RecentROM = [ # ostatnie ]\n  \"D:/a \\\"b\\\".nds\",\n]\nx = 3\n");
        // Nie do odczytania: plik zostaje bez zmian, a kopia gracza nie dostaje cudzych wartości.
        const std::string odd = "a = \"\"\"\nx\n\"\"\"\nx = 1\n";
        put(melon.emulator / "melonDS.toml", odd);
        REQUIRE(app::load_emu_profile(melon, d.path / "ala", "konto_ala").has_value());
        REQUIRE(app::save_emu_profile(melon, d.path / "ala", "konto_ala").has_value());
        CHECK(text(melon.emulator / "melonDS.toml") == odd);
        CHECK(text(d.path / "ala" / "melonDS.toml") == "RecentROM = []\nx = 3\n");
        const app::EmuProfile ra{"retroarch", d.path / "ra", d.path / "stan2"};
        put(ra.emulator / "retroarch.cfg", "a = 1\n#include \"moje.cfg\"\n");
        put(d.path / "ala" / "retroarch.cfg", "a = 2\n");
        REQUIRE(app::load_emu_profile(ra, d.path / "ala", "konto_ala").has_value());
        CHECK(text(ra.emulator / "retroarch.cfg") == "#include \"moje.cfg\"\na = 2\n");
    }

    // YAML: wartości komputera wracają do swojej sekcji.
    const Dir dir;
    const app::EmuProfile emu{"rpcs3", dir.path / "emu", dir.path / "stan"};
    put(emu.emulator / "config" / "config.yml", "Video:\n  Vulkan:\n    Adapter: RTX\n    Async: true\n");
    put(dir.path / "ala" / "config.yml", "Video:\n  Vulkan:\n    Async: false\n");
    REQUIRE(app::load_emu_profile(emu, dir.path / "ala", "konto_ala").has_value());
    CHECK(text(emu.emulator / "config" / "config.yml") ==
          "Video:\n  Vulkan:\n    Adapter: RTX\n    Async: false\n");
}

TEST_CASE("6d-3: przerwana gra nie miesza ustawien graczy", "[fast][client]") {
    const Dir dir;
    const app::EmuProfile emu{"pcsx2", dir.path / "emu", dir.path / "stan"};
    const fs::path ini = emu.emulator / "inis" / "PCSX2.ini";
    put(ini, "[EmuCore/GS]\nAdapter = RTX\nupscale_multiplier = 4\n");
    REQUIRE(app::load_emu_profile(emu, dir.path / "ala", "konto_ala").has_value());
    REQUIRE(app::save_emu_profile(emu, dir.path / "ala", "konto_ala").has_value());

    // Ola gra, a klient ginie przed zapisem: zmiany są Oli, także gdy nie miała jeszcze kopii.
    SECTION("bez kopii") {}
    SECTION("z kopia") {
        put(dir.path / "ola" / "inis" / "PCSX2.ini", "[EmuCore/GS]\nupscale_multiplier = 1\n");
    }
    REQUIRE(app::load_emu_profile(emu, dir.path / "ola", "konto_ola").has_value());
    CHECK_FALSE(app::changed_outside(emu));
    put(ini, "[EmuCore/GS]\nupscale_multiplier = 8\n");
    CHECK(app::changed_outside(emu) == "konto_ola");

    app::forget_changes(emu.state, "konto_ala");  // cudze zmiany zostają do zapisania
    CHECK(app::changed_outside(emu) == "konto_ola");
    app::forget_changes(emu.state, "konto_ola");
    CHECK_FALSE(app::changed_outside(emu));

    // Wczytanie przerwane w połowie nie należy do nikogo.
    REQUIRE(app::save_emu_profile(emu, dir.path / "ala", "konto_ala").has_value());
    put(dir.path / "ola" / "gamesettings" / "a.ini", "[EmuCore]\nx = 1\n");
    put(emu.emulator / "gamesettings", "plik zamiast folderu");
    CHECK_FALSE(app::load_emu_profile(emu, dir.path / "ola", "konto_ola").has_value());
    CHECK_FALSE(app::changed_outside(emu));
}

TEST_CASE("6d-3: plik uszkodzony, za duzy i glowny zostaja", "[fast][client]") {
    const Dir dir;
    const app::EmuProfile emu{"pcsx2", dir.path / "emu", dir.path / "stan"};
    const fs::path ala = dir.path / "ala";
    put(emu.emulator / "inis" / "PCSX2.ini", "[Folders]\nBios = D:\\b\n");
    put(emu.emulator / "gamesettings" / "duzy.ini", "[a]\nx = 1\n");
    REQUIRE(app::save_emu_profile(emu, ala, "konto_ala").has_value());
    put(emu.emulator / "gamesettings" / "duzy.ini", std::string((1U << 20U) + 1, 'x'));
    REQUIRE(app::save_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(ala / "gamesettings" / "duzy.ini") == "[a]\nx = 1\n");
    put(emu.emulator / "gamesettings" / "duzy.ini", std::string("[a]\n\0x", 6));
    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(emu.emulator / "gamesettings" / "duzy.ini") == "[a]\nx = 1\n");
    CHECK(backups(emu, "gamesettings/duzy.ini") == 1);
    fs::remove(ala / "inis" / "PCSX2.ini");
    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(emu.emulator / "inis" / "PCSX2.ini") == "[Folders]\nBios = D:\\b\n");
}

TEST_CASE("6d-3: plik o nieznanej skladni zostaje nietkniety", "[fast][client]") {
    const Dir dir;
    const app::EmuProfile emu{"xemu", dir.path / "emu", dir.path / "stan"};
    const fs::path ala = dir.path / "ala";
    const std::string foreign = "d = 2\nc = \"\"\"x\"\"\"\n";
    put(ala / "xemu.toml", "d = 1\n");
    put(emu.emulator / "xemu.toml", foreign);
    REQUIRE(app::load_emu_profile(emu, ala, "konto_ala").has_value());
    CHECK(text(emu.emulator / "xemu.toml") == foreign);
    CHECK_FALSE(fs::exists(emu.state / "poprzednie"));
}

TEST_CASE("6d-3: plik z serwera nie obejdzie reguly", "[fast][client]") {
    struct Case {
        const char *family, *file, *in, *out;
    };
    for (const Case& c : {
             Case{"retroarch", "retroarch.cfg",
                  "[x]\ncheevos_custom_host = \"zly\"\nvideo_smooth = \"true\"\n",
                  "[x]\nvideo_smooth = \"true\"\n"},
             Case{"retroarch", "config/Rdzen/Rdzen.CFG",
                  "#include \"zly.cfg\"\n  #reference \"x\"\ncheevos_custom_host = \"zly\"\n"
                  "audio_dsp_plugin = \"config/x.dsp\"\nvideo_filter = \"x\"\nnetwork_remote_enable = "
                  "\"true\"\n"
                  "twitch_stream_key = \"x\"\nvideo_shader = \"~\\x\"\nmenu_driver = \"ozone\"\n",
                  "menu_driver = \"ozone\"\n"},
             Case{"retroarch", "config/a.opt",
                  "a = \"..\\x\"\nb = \"../x\"\nc = \"/x\"\nd = \":\\x\"\ne = \"16:9\"\n", "e = \"16:9\"\n"},
             Case{"pcsx2", "gamesettings/X.INI", "[Folders] ; x\nBios = b\n[EmuCore]\ny = 1\n",
                  "[Folders]\n[EmuCore]\ny = 1\n"},
             Case{"rpcs3", "custom_configs/x.YML",
                  "Miscellaneous:\n  GDB Server: 0.0.0.0\nAudio: {Audio Device: x}\n", "Miscellaneous:\n"},
             Case{"xemu", "xemu.toml",
                  "a = { rom = 'D:/x' }\nb = \"D\\u003a\"\nc = [\n 'D:/x',\n]\nd = 1\ne = [\n  [1, 2],\n  "
                  "[3]\n]\nf = 2\n",
                  "d = 1\ne = [\n  [1, 2],\n  [3]\n]\nf = 2\n"},
             // Komentarz nie zamyka tablicy: pierwszy plik jest niepoprawny, drugi nie.
             Case{"xemu", "xemu.toml", "d = 1\nc = [ # ]\n[sys.files]\nx = 1\n", "d = 1\n"},
             Case{"xemu", "xemu.toml", "c = [ # ]\n  1, # [\n]\nd = 1\n", "c = [ # ]\n  1, # [\n]\nd = 1\n"},
             Case{"xemu", "xemu.toml", "d = 1\nc = [\"a\\", "d = 1\n"},
             Case{"xemu", "xemu.toml", "d = 1\nc = [\n[sys.files]\nx = [\n", "d = 1\n"},
             Case{"pcsx2", "inis/PCSX2.ini", "[Folders]\n[a..b]\nBios = obce\n[EmuCore]\ny = 1\n",
                  "[Folders]\n[a..b]\nBios = obce\n[EmuCore]\ny = 1\n"},
             Case{"snes9x", "snes9x.conf",
                  "[Settings\\Win\\Files]\nDir:SRAM = .\\Saves\n[Display\\Win]\nStretch = 1\nOutputDriver = "
                  "2\n",
                  "[Settings\\Win\\Files]\n[Display\\Win]\nStretch = 1\n"},
             Case{"xemu", "xemu.toml", "[sys]\n[\"\\u0061\"]\nx = 1\n[b]\ny = 1\n", "[sys]\n[b]\ny = 1\n"},
             Case{"rpcs3", "config.yml",
                  "Audio:\n  \"\\x61\":\n    y: 1\n  z: {q: 1}\n    w: 1\n  {Audio Device: x}\n  Volume: &a "
                  "5\nCore:\n  - "
                  "/x\n  - lib:lle\n",
                  "Audio:\nCore:\n  - lib:lle\n"},
             Case{"retroarch", "config/x.dll", "a = 1\n", ""},
             Case{"retroarch", "retroarch.cfg", "a = 1\rcheevos_token = 2\n", ""},
         }) {
        INFO(c.family << " " << c.file);
        CHECK(app::portable_settings(c.family, c.file, c.in) == c.out);
    }
    for (const char* family :
         {"ares", "retroarch", "dolphin"}) {  // długie klucze: bez wyjątku z `std::regex`
        CHECK(app::portable_settings(family, "x.cfg", std::string(500, 'a') + " = 1\n").empty());
        CHECK_FALSE(app::portable_settings(family, "x.cfg", std::string(120, 'a') + " = 1\n").empty());
    }
}

TEST_CASE("6d-3: ustawienia na dwoch komputerach bez pytania gracza", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    const app::SaveGame game{"konto_alice", "dolphin", "_", app::SaveSync::kSettings};
    struct Computer {
        fs::path root;
        es::db::Database db;
        app::SaveSync sync;
        Computer(const fs::path& dir, app::Session& s)
            : root(dir), db(infra::open_client_db(dir.string() + ".sqlite").value()), sync(s, db) {}
    };
    Computer a(f.dir.path / "a", session);
    Computer b(f.dir.path / "b", session);
    const auto file = [&](const Computer& c) {
        return app::SaveSync::dir_of(c.root, game) / "Config" / "GFX.ini";
    };
    const auto run = [&](Computer& c) {
        const auto r = c.sync.sync(c.root, game, app::SaveChoice::ask, {});
        REQUIRE(r.has_value());
        CHECK_FALSE(r->has_value());  // nigdy pytania
    };
    put(file(a), "a1");
    run(a);
    put(file(b), "kopia innego gracza");  // pierwsza wymiana z tego komputera: wygrywa serwer
    run(b);
    CHECK(text(file(b)) == "a1");
    put(file(a), "a2 dluzsze");
    run(a);
    put(file(b), "b2 najnowsze");
    fs::last_write_time(file(b), fs::file_time_type::clock::now() + std::chrono::hours(1));
    run(b);
    CHECK(text(file(b)) == "b2 najnowsze");
    run(a);
    CHECK(text(file(a)) == "b2 najnowsze");
    CHECK(a.sync.versions(game).value().size() == 2);

    put(file(a), "bez polaczenia");
    CHECK(a.sync.catch_up(a.root, game.account, {}).value().done == 1);
}
