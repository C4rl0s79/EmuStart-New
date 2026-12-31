// A3: wybór emulatora na Androidzie i plik ustawień gracza dla RetroArcha.
#include "es/cli/app/device_launch.hpp"
#include "es/cli/app/save_states.hpp"

#include <archive.h>
#include <archive_entry.h>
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

namespace {

void write_test_p2s(const fs::path& file, const std::string& version) {
    fs::create_directories(file.parent_path());
    struct archive* ar = archive_write_new();
    REQUIRE(ar != nullptr);
    REQUIRE(archive_write_set_format_zip(ar) == ARCHIVE_OK);
#ifdef _WIN32
    REQUIRE(archive_write_open_filename_w(ar, file.c_str()) == ARCHIVE_OK);
#else
    REQUIRE(archive_write_open_filename(ar, file.string().c_str()) == ARCHIVE_OK);
#endif
    struct archive_entry* entry = archive_entry_new();
    archive_entry_set_pathname(entry, "PCSX2 Savestate Version.id");
    archive_entry_set_size(entry, static_cast<la_int64_t>(version.size()));
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    REQUIRE(archive_write_header(ar, entry) == ARCHIVE_OK);
    REQUIRE(archive_write_data(ar, version.data(), version.size()) ==
            static_cast<la_ssize_t>(version.size()));
    archive_entry_free(entry);
    REQUIRE(archive_write_close(ar) == ARCHIVE_OK);
    archive_write_free(ar);
}

}  // namespace

TEST_CASE("A4-6: podmiana karty ArmSX2 i wymiana stanow p2s ze zgodna wersja", "[fast][client]") {
    const fs::path dir = fs::temp_directory_path() / ("es_armsx2_saves_" + std::to_string(_getpid()));
    const fs::path shared = dir / "shared";
    const fs::path ps2 = dir / "Armsx2";
    const fs::path saves_a = shared / "saves" / "gracz" / "pcsx2" / "_" / "gra_a";
    const fs::path saves_b = shared / "saves" / "gracz" / "pcsx2" / "_" / "gra_b";
    fs::create_directories(ps2 / "memcards");
    fs::create_directories(ps2 / "sstates");
    fs::create_directories(saves_a / "states");
    fs::create_directories(saves_b / "states");

    const auto read_file = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };

    // Urządzenie ma własną kartę `mcd001.ps2` i stan o wersji `0x9A59`.
    {
        std::ofstream(ps2 / "memcards" / "mcd001.ps2", std::ios::binary) << "karta_urzadzenia";
    }
    write_test_p2s(ps2 / "sstates" / "SLUS-1 (AA).00.p2s", std::string("\x00\x00\x59\x9aUnknownA", 12));
    write_test_p2s(saves_a / "states" / "SLUS-1 (AA).01.p2s", std::string("\x00\x00\x59\x9aUnknownB", 12));
    write_test_p2s(saves_a / "states" / "SLUS-1 (AA).02.p2s",
                   std::string("\x00\x00\x58\x9aUnknownB", 12));  // niezgodna wersja

    // Pierwszy start gry A z wybranym stanem 01: odkłada kartę urządzenia i nie kopiuje jej do gry A,
    // stan 01 trafia do ArmSX2 jako slot 00 i `.autosave.p2s`.
    const auto before = app::snapshot_p2s_stamps(ps2 / "sstates");
    REQUIRE(before.size() == 1);
    REQUIRE(app::begin_armsx2_saves(shared, ps2, saves_a, "SLUS-1 (AA).01.p2s").has_value());
    CHECK_FALSE(fs::exists(saves_a / "Mcd001.ps2"));
    CHECK_FALSE(fs::exists(ps2 / "memcards" / "mcd001.ps2"));
    CHECK(fs::exists(ps2 / "sstates" / "SLUS-1 (AA).00.p2s"));
    CHECK(read_file(ps2 / "sstates" / "SLUS-1 (AA).00.p2s") != "");
    CHECK(fs::exists(ps2 / "sstates" / "SLUS-1 (AA).autosave.p2s"));
    CHECK_FALSE(fs::exists(ps2 / "sstates" / "SLUS-1 (AA).02.p2s"));

    // Symulacja gry: ArmSX2 zmienia kartę i zapisuje nowy stan w slocie 02 (w PCSX2 to slot 03) oraz
    // `.backup`.
    {
        std::ofstream(ps2 / "memcards" / "mcd001.ps2", std::ios::binary) << "karta_po_grze_a";
    }
    write_test_p2s(ps2 / "sstates" / "SLUS-1 (AA).02.p2s", std::string("\x00\x00\x59\x9a", 4));
    write_test_p2s(ps2 / "sstates" / "SLUS-1 (AA).02.p2s.backup", std::string("\x00\x00\x59\x9a", 4));

    REQUIRE(app::collect_armsx2_states(ps2, saves_a / "states", before).has_value());
    REQUIRE(app::leave_armsx2_saves(shared).has_value());

    CHECK(read_file(saves_a / "Mcd001.ps2") == "karta_po_grze_a");
    CHECK(read_file(ps2 / "memcards" / "mcd001.ps2") == "karta_urzadzenia");
    CHECK(fs::exists(saves_a / "states" / "SLUS-1 (AA).03.p2s"));
    CHECK_FALSE(fs::exists(saves_a / "states" / "SLUS-1 (AA).02.p2s.backup"));
    CHECK_FALSE(fs::exists(saves_a / "states" / "SLUS-1 (AA).03.p2s.backup"));

    // Przerwana sesja gry B: kolejny start sam odzyskuje jej kartę przed podmianą.
    {
        std::ofstream(saves_b / "Mcd001.ps2", std::ios::binary) << "karta_b";
    }
    REQUIRE(app::begin_armsx2_saves(shared, ps2, saves_b).has_value());
    {
        std::ofstream(ps2 / "memcards" / "mcd001.ps2", std::ios::binary) << "karta_b_zmieniona";
    }
    REQUIRE(app::leave_armsx2_saves(shared).has_value());
    CHECK(read_file(saves_b / "Mcd001.ps2") == "karta_b_zmieniona");
    CHECK(read_file(ps2 / "memcards" / "mcd001.ps2") == "karta_urzadzenia");

    // Stary stan `.00.p2s` na PC jest automatycznie przenoszony na wolny slot `01..10`.
    write_test_p2s(saves_b / "states" / "SLUS-2 (BB).00.p2s", std::string("\x00\x00\x59\x9a", 4));
    app::promote_zero_p2s_states(saves_b / "states");
    CHECK_FALSE(fs::exists(saves_b / "states" / "SLUS-2 (BB).00.p2s"));
    CHECK(fs::exists(saves_b / "states" / "SLUS-2 (BB).01.p2s"));

    std::error_code ec;
    fs::remove_all(dir, ec);
}
