// 6c-4: zapisy emulatorów ze wspólnym folderem, osobne dla gracza i gry.
#include "server_fixture.hpp"

#include "es/cli/app/save_swap.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/common/path.hpp"

#include <fstream>
#include <iterator>
#include <string>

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

// Ile kopii odłożonych plików o tej treści.
int aside(const fs::path& root, const std::string& body) {
    int n = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root / "data" / "zapisy-emulatorow", ec), end; !ec && it != end;
         it.increment(ec)) {
        n += it->is_regular_file() && text(it->path()) == body ? 1 : 0;
    }
    return n;
}

}  // namespace

TEST_CASE("6c-4: dwoch graczy i dwie gry w jednym folderze emulatora", "[fast][client]") {
    const Dir d;
    const fs::path emu = d.path / "emu";
    const fs::path live = emu / "memstick" / "PSP" / "SAVEDATA";
    const fs::path ala = d.path / "ala";
    const fs::path ola = d.path / "ola";
    put(live / "INNA" / "DATA.BIN", "inna gra");

    // Ala gra pierwszy raz: do paczki idzie tylko to, co gra dodała.
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, ala).has_value());
    put(live / "GRA01" / "DATA.BIN", "ala 1");
    put(emu / "memstick" / "PSP" / "PPSSPP_STATE" / "GRA_1.ppst", "stan ali");
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(ala / "SAVEDATA" / "GRA01" / "DATA.BIN") == "ala 1");
    CHECK(text(ala / "states" / "GRA_1.ppst") == "stan ali");
    CHECK_FALSE(fs::exists(ala / "SAVEDATA" / "INNA"));
    CHECK_FALSE(fs::exists(live / "GRA01"));
    CHECK(text(live / "INNA" / "DATA.BIN") == "inna gra");

    // Ola nie widzi zapisów Ali.
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, ola).has_value());
    CHECK_FALSE(fs::exists(live / "GRA01"));
    put(live / "GRA01" / "DATA.BIN", "ola 1");
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(ola / "SAVEDATA" / "GRA01" / "DATA.BIN") == "ola 1");

    // Ala wraca do swoich; zapis usunięty w grze znika z paczki, ale ma kopię.
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, ala).has_value());
    CHECK(text(live / "GRA01" / "DATA.BIN") == "ala 1");
    fs::remove_all(live / "GRA01");
    put(live / "GRA02" / "DATA.BIN", "ala 2");
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK_FALSE(fs::exists(ala / "SAVEDATA" / "GRA01"));
    CHECK(text(ala / "SAVEDATA" / "GRA02" / "DATA.BIN") == "ala 2");
    CHECK(aside(d.path, "ala 1") == 1);
    CHECK(text(ola / "SAVEDATA" / "GRA01" / "DATA.BIN") == "ola 1");
}

TEST_CASE("6c-4: zapis o tej samej nazwie w emulatorze nie ginie", "[fast][client]") {
    const Dir d;
    const fs::path live = d.path / "emu" / "dev_hdd0" / "home" / "00000001" / "savedata";
    put(live / "BLES1" / "PARAM.SFO", "sprzed zmiany");
    put(d.path / "ala" / "savedata" / "BLES1" / "PARAM.SFO", "ali");
    REQUIRE(app::enter_saves(d.path, "rpcs3", d.path / "emu", d.path / "ala").has_value());
    CHECK(text(live / "BLES1" / "PARAM.SFO") == "ali");
    CHECK(aside(d.path, "sprzed zmiany") == 1);
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(d.path / "ala" / "savedata" / "BLES1" / "PARAM.SFO") == "ali");
}

TEST_CASE("6c-4: pusty folder w paczce nie zastepuje zapisu", "[fast][client]") {
    const Dir d;
    const fs::path live = d.path / "emu" / "memstick" / "PSP" / "SAVEDATA";
    put(live / "GRA01" / "DATA.BIN", "zapis");
    fs::create_directories(d.path / "ala" / "SAVEDATA" / "GRA01");
    REQUIRE(app::enter_saves(d.path, "ppsspp", d.path / "emu", d.path / "ala").has_value());
    CHECK(text(live / "GRA01" / "DATA.BIN") == "zapis");
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(live / "GRA01" / "DATA.BIN") == "zapis");
}

TEST_CASE("6c-4: po awarii zapisy trafiaja do gracza, ktory gral", "[fast][client]") {
    const Dir d;
    const fs::path emu = d.path / "emu";
    const fs::path live = emu / "memstick" / "PSP" / "SAVEDATA";
    put(d.path / "ala" / "SAVEDATA" / "GRA01" / "DATA.BIN", "stare");
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, d.path / "ala").has_value());
    put(live / "GRA01" / "DATA.BIN", "nowe, dłuższe");

    // Klient padł; następna gra innego gracza najpierw kończy poprzednią.
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, d.path / "ola").has_value());
    CHECK(text(d.path / "ala" / "SAVEDATA" / "GRA01" / "DATA.BIN") == "nowe, dłuższe");
    CHECK_FALSE(fs::exists(live / "GRA01"));
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK_FALSE(fs::exists(d.path / "ola" / "SAVEDATA"));

    // Przerwa w trakcie wstawiania: brak pliku w emulatorze nie znaczy, że usunął go gracz.
    const fs::path journal = d.path / "data" / "sessions" / "zapisy.json";
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, d.path / "ala").has_value());
    std::string half = text(journal);
    half.replace(half.find("\"play\""), 6, "\"copy\"");
    put(journal, half);
    fs::remove_all(live / "GRA01");
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(d.path / "ala" / "SAVEDATA" / "GRA01" / "DATA.BIN") == "nowe, dłuższe");
    CHECK_FALSE(fs::exists(journal));

    // Uszkodzony dziennik nie blokuje gier na zawsze.
    put(journal, "{\"family\":");
    CHECK(app::leave_saves(d.path).has_value());
    CHECK(fs::exists(d.path / "data" / "sessions" / "zapisy.json.uszkodzony"));

    // Zniknął cały folder emulatora (np. odinstalowany): paczka zostaje.
    REQUIRE(app::enter_saves(d.path, "ppsspp", emu, d.path / "ala").has_value());
    fs::remove_all(emu);
    REQUIRE(app::leave_saves(d.path).has_value());
    CHECK(text(d.path / "ala" / "SAVEDATA" / "GRA01" / "DATA.BIN") == "nowe, dłuższe");
}

TEST_CASE("6c-4: co jest zapisem gry w kazdym emulatorze", "[fast][client]") {
    struct Case {
        const char* family;
        const char* file;   // w folderze emulatora
        const char* saved;  // w paczce; pusto = zostaje w emulatorze
    };
    for (const Case& c : {
             Case{"dolphin", "User/GC/USA/Card A/01-GALE-a.gci", "GC/USA/Card A/01-GALE-a.gci"},
             Case{"dolphin", "User/GC/MemoryCardA.USA.raw", ""},
             Case{"dolphin", "User/Wii/title/00010000/524d4750/data/a.bin", "Wii/524d4750/data/a.bin"},
             Case{"dolphin", "User/Wii/title/00000001/00000002/data/setting.txt", ""},
             Case{"dolphin", "User/StateSaves/GALE01.s01", "states/GALE01.s01"},
             Case{"flycast", "data/T1234M_vmu_save_A1.bin", "VMU/T1234M_vmu_save_A1.bin"},
             Case{"flycast", "data/vmu_save_A2.bin", ""},
             Case{"flycast", "data/dc_nvmem.bin", ""},
             Case{"vita3k", "portable/fs/ux0/user/00/savedata/PCSA1/a", "savedata/PCSA1/a"},
             Case{"xenia", "content/E0/4D53/00000001/zapis/a", "content/E0/4D53/00000001/zapis/a"},
             Case{"xenia", "content/E0/4D53/Headers/00000001/zapis.header",
                  "Headers/E0/4D53/Headers/00000001/zapis.header"},
             Case{"xenia", "content/0/4D53/00000002/dodatek/a", ""},
         }) {
        CAPTURE(c.family, c.file);
        const Dir d;
        const fs::path live = d.path / "emu" / es::common::path_of(c.file);
        REQUIRE(app::enter_saves(d.path, c.family, d.path / "emu", d.path / "ala").has_value());
        put(live, "zapis");
        REQUIRE(app::leave_saves(d.path).has_value());
        const bool taken = *c.saved != '\0';
        CHECK(fs::exists(live) != taken);
        if (taken) {
            CHECK(text(d.path / "ala" / es::common::path_of(c.saved)) == "zapis");
            REQUIRE(app::enter_saves(d.path, c.family, d.path / "emu", d.path / "ala").has_value());
            CHECK(text(live) == "zapis");
            REQUIRE(app::leave_saves(d.path).has_value());
        } else {
            CHECK_FALSE(fs::exists(d.path / "ala"));
        }
    }
    CHECK(app::SaveSync::synced("xenia"));
    CHECK(app::SaveSync::synced("mgba"));
    CHECK_FALSE(app::SaveSync::synced("xemu"));
    CHECK_FALSE(app::SaveSync::supported("ppsspp"));
}
