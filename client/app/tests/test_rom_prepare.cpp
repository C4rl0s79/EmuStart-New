// Plik gry dla emulatora (6b-11c): wybór programu, płyt i ROM-u, archiwa rozpakowane prawdziwym es-extract.
#include "es/cli/app/rom_prepare.hpp"
#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <fstream>

using namespace es::cli::app;
namespace fs = std::filesystem;

namespace {

using Names = std::vector<std::string>;

struct Temp {
    fs::path path = fs::temp_directory_path() / ("es_rom_" + std::to_string(GetCurrentProcessId()));
    Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path / "rom");
    }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    Temp(const Temp&) = delete;
    Temp& operator=(const Temp&) = delete;
};

void u16(std::string& s, unsigned v) {
    s += static_cast<char>(v & 0xFFU);
    s += static_cast<char>((v >> 8U) & 0xFFU);
}
void u32(std::string& s, unsigned v) {
    u16(s, v & 0xFFFFU);
    u16(s, v >> 16U);
}

unsigned crc32_of(const std::string& s) {
    unsigned c = 0xFFFFFFFFU;
    for (const char ch : s) {
        c ^= static_cast<unsigned char>(ch);
        for (int i = 0; i < 8; ++i) {
            c = (c >> 1U) ^ ((c & 1U) != 0 ? 0xEDB88320U : 0U);
        }
    }
    return ~c;
}

// ZIP bez kompresji.
void write_zip(const fs::path& file, const std::vector<std::pair<std::string, std::string>>& items) {
    std::string out;
    std::string central;
    for (const auto& [name, data] : items) {
        std::string common;
        u16(common, 0);  // flagi
        u16(common, 0);  // bez kompresji
        u32(common, 0x5A210000U);
        u32(common, crc32_of(data));
        u32(common, static_cast<unsigned>(data.size()));
        u32(common, static_cast<unsigned>(data.size()));
        u16(common, static_cast<unsigned>(name.size()));
        u16(common, 0);
        const auto offset = static_cast<unsigned>(out.size());
        u32(out, 0x04034B50U);
        u16(out, 20);
        out += common + name + data;
        u32(central, 0x02014B50U);
        u16(central, 20);
        u16(central, 20);
        central += common;
        u16(central, 0);
        u16(central, 0);
        u16(central, 0);
        u32(central, 0);
        u32(central, offset);
        central += name;
    }
    const auto start = static_cast<unsigned>(out.size());
    out += central;
    u32(out, 0x06054B50U);
    u32(out, 0);
    u16(out, static_cast<unsigned>(items.size()));
    u16(out, static_cast<unsigned>(items.size()));
    u32(out, static_cast<unsigned>(central.size()));
    u32(out, start);
    u16(out, 0);
    std::ofstream(file, std::ios::binary) << out;
}

RomSource source(const Temp& t, const std::string& entry, const std::string& emulator, Names exts) {
    RomSource s;
    s.dir = t.path / "rom";
    s.entry = entry;
    s.files = {entry};
    s.exts = std::move(exts);
    s.emulator = emulator;
    s.work_dir = t.path / "praca";
    s.extractor = fs::path(ES_EXTRACT_EXE);
    return s;
}

}  // namespace

TEST_CASE("6b-11c: program emulatora z pakietu", "[fast][client]") {
    CHECK(pick_emulator_exe({"retroarch_angle.exe", "retroarch.exe", "retroarch.cfg"}, "retroarch") ==
          "retroarch.exe");
    CHECK(pick_emulator_exe({"DolphinTool.exe", "Updater.exe", "Dolphin.exe"}, "dolphin") == "Dolphin.exe");
    CHECK(pick_emulator_exe({"azahar-room.exe", "azahar.exe"}, "azahar") == "azahar.exe");
    CHECK(pick_emulator_exe({"old/mgba.exe", "app/mGBA.exe"}, "mgba") == "app/mGBA.exe");
    CHECK_FALSE(pick_emulator_exe({"pcsx2-qt.exe"}, "duckstation").has_value());
}

TEST_CASE("6b-11c: plyty i pliki gry", "[fast][client]") {
    CHECK(disc_entries({"G (Disc 10).chd", "G (Disc 2).chd", "G (Disc 1).chd"}) ==
          Names{"G (Disc 1).chd", "G (Disc 2).chd", "G (Disc 10).chd"});
    CHECK(disc_entries({"G (Disc 1).bin", "G (Disc 1).cue", "G (Disc 2).ccd", "G (Disc 2).img"}) ==
          Names{"G (Disc 1).cue", "G (Disc 2).ccd"});
    CHECK(pick_roms({"a.sfc", "a.msu", "a-1.pcm"}, {"sfc", "smc"}) == Names{"a.sfc"});
    CHECK(pick_roms({"a.xyz", "opis.txt"}, {"sfc"}) == Names{"a.xyz"});
    CHECK(pick_roms({"a.msu", "a-1.pcm"}, {"sfc"}).empty());
}

TEST_CASE("SNES MSU-1: rozpakowanie calego ZIP przed startem RetroArch", "[fast][client]") {
    const Temp t;
    auto s = source(t, "Gra.zip", "retroarch.exe", {"sfc", "smc"});
    s.snes_msu1 = true;
    const auto zip = s.dir / s.entry;
    write_zip(zip, {{"Gra/Gra.SMC", "abc"}, {"Gra/Gra.msu", ""}, {"Gra/Gra-1.pcm", "music"}});
    const auto bytes = fs::file_size(zip);
    auto r = prepare_rom(s);
    REQUIRE(r.has_value());
    CHECK(r->rom == s.work_dir / "rom" / "Gra" / "Gra.SMC");
    CHECK(fs::file_size(r->rom.parent_path() / "Gra-1.pcm") == 5);
    CHECK(fs::exists(r->rom.parent_path() / "Gra.msu"));
    CHECK(fs::file_size(zip) == bytes);
    write_zip(zip, {{"Gra.sfc", "abc"}});
    r = prepare_rom(s);
    REQUIRE(r.has_value());
    CHECK(r->rom == s.work_dir / "rom" / "Gra.sfc");
    write_zip(zip, {{"Gra-1.pcm", "music"}});
    CHECK_FALSE(prepare_rom(s).has_value());
}

TEST_CASE("6b-11c: archiwa z gra", "[fast][client]") {
    const Temp t;
    const fs::path rom = t.path / "rom";

    write_zip(rom / "jedna.zip", {{"Gra.sfc", "abc"}});
    // RetroArch czyta archiwum z jednym plikiem sam, inny emulator dostaje rozpakowany plik.
    auto r = prepare_rom(source(t, "jedna.zip", "retroarch.exe", {"sfc"}));
    REQUIRE(r.has_value());
    CHECK(r->rom == rom / "jedna.zip");
    r = prepare_rom(source(t, "jedna.zip", "duckstation.exe", {"sfc"}));
    REQUIRE(r.has_value());
    CHECK(r->rom == t.path / "praca" / "rom" / "Gra.sfc");
    CHECK(fs::file_size(r->rom) == 3);

    // Muzyka MSU-1 większa od ROM-u: cała paczka rozpakowana, grą zostaje ROM.
    write_zip(rom / "msu.zip", {{"Gra.sfc", "abc"}, {"Gra.msu", ""}, {"Gra-1.pcm", std::string(500, 'x')}});
    r = prepare_rom(source(t, "msu.zip", "retroarch.exe", {"sfc"}));
    REQUIRE(r.has_value());
    CHECK(r->rom.filename() == "Gra.sfc");
    CHECK(fs::exists(r->rom.parent_path() / "Gra-1.pcm"));
    CHECK_FALSE(fs::exists(t.path / "praca" / "rom" / "jedna"));

    write_zip(rom / "dyski.zip", {{"G (Disk 2).adf", "2"}, {"G (Disk 1).adf", "1"}, {"info.nfo", "x"}});
    r = prepare_rom(source(t, "dyski.zip", "retroarch.exe", {"adf"}));
    REQUIRE(r.has_value());
    REQUIRE(r->discs.size() == 2);
    CHECK(r->discs.front().filename() == "G (Disk 1).adf");
    CHECK(r->rom == r->discs.front());

    write_zip(rom / "muzyka.zip", {{"a.msu", "1"}, {"a-1.pcm", "2"}});
    CHECK_FALSE(prepare_rom(source(t, "muzyka.zip", "retroarch.exe", {"sfc"})).has_value());
    std::ofstream(rom / "zepsuty.zip") << "to nie jest archiwum";
    CHECK_FALSE(prepare_rom(source(t, "zepsuty.zip", "retroarch.exe", {"sfc"})).has_value());

    auto arcade = source(t, "msu.zip", "mame.exe", {});
    arcade.arcade = true;
    CHECK(prepare_rom(arcade)->rom == rom / "msu.zip");
}

TEST_CASE("6b-11c: gra na kilku plytach", "[fast][client]") {
    const Temp t;
    const fs::path rom = t.path / "rom";
    auto s = source(t, "G (Disc 1).cue", "retroarch.exe", {"cue"});
    s.files = {"G (Disc 1).bin", "G (Disc 1).cue", "G (Disc 2).bin", "G (Disc 2).cue"};
    s.disc_count = 2;
    CHECK(prepare_rom(s)->discs == std::vector<fs::path>{rom / "G (Disc 1).cue", rom / "G (Disc 2).cue"});

    s.entry = "G.m3u";
    s.files.emplace_back("G.m3u");
    CHECK(prepare_rom(s)->rom == rom / "G.m3u");
    s.emulator = "pcsx2-qt.exe";  // nie zna playlist: pierwsza płyta
    CHECK(prepare_rom(s)->rom == rom / "G (Disc 1).cue");
}
