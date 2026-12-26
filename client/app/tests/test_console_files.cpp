#include "es/cli/app/console_files.hpp"
#include "es/cli/app/emu_launcher.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <windows.h>
#include <winioctl.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace app = es::cli::app;

namespace {

struct Folder {
    fs::path path = fs::temp_directory_path() / ("es_konsola_" + std::to_string(std::random_device{}()));
    Folder() { fs::create_directories(path); }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    Folder(Folder&&) = delete;
    Folder& operator=(Folder&&) = delete;
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Obraz z samym znacznikiem gry pod wskazanym adresem; rzadki, żeby nie zajmował setek megabajtów.
void disc(const fs::path& p, LONGLONG at) {
    HANDLE h =
        CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    DWORD n = 0;
    DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr);
    LARGE_INTEGER to{};
    to.QuadPart = at;
    CHECK(SetFilePointerEx(h, to, nullptr, FILE_BEGIN) != 0);
    CHECK(WriteFile(h, "MICROSOFT*XBOX*MEDIA", 20, &n, nullptr) != 0);
    CloseHandle(h);
}

}  // namespace

TEST_CASE("8-40: kopia calej plyty z Xboxa wskazuje emulatorowi poczatek gry", "[fast][client]") {
    const Folder d;
    const fs::path game = d.path / "gra, sama.iso";
    const fs::path full = d.path / "gra (USA).iso";
    const fs::path other = d.path / "inny.iso";
    disc(game, 0x10000);
    disc(full, 0x18310000);
    put(other, "x");
    CHECK(app::xemu_disc(game) == es::common::utf8_of(game));
    CHECK(app::xemu_disc(other) ==
          es::common::utf8_of(other));  // nieznany: emulator sam powie, co jest nie tak
    const std::string option = app::xemu_disc(full);
    REQUIRE(option.starts_with("json:"));
    const auto json = boost::json::parse(option.substr(5));
    CHECK(json.at("driver") == "raw");
    CHECK(json.at("offset") == 405798912);
    CHECK(json.at("file").at("filename").as_string() == es::common::utf8_of(full));

    app::EmuLaunchRequest req;
    req.game_id = "emu:xbox:1";
    req.emulator_exe = d.path / "emu/xemu.exe";
    put(req.emulator_exe, "x");
    req.rom_path = full;
    req.save_dir = req.state_dir = req.config_dir = req.bios_dir = d.path / "z";
    const auto spec = app::prepare_emu_launch(req);
    REQUIRE(spec.has_value());
    CHECK(spec->args == std::vector<std::string>{"-full-screen", "-dvd_path", option});
}

TEST_CASE("8-34: oprogramowanie konsoli instaluje sie raz, a brak pliku ma zrozumialy opis",
          "[fast][client]") {
    const Folder d;
    const fs::path emu = d.path / "emu";
    put(emu / "rpcs3.exe", "x");
    std::vector<std::wstring> runs;
    bool works = true;
    const app::RunIn run = [&](const fs::path&, const std::wstring& args, const fs::path& cwd) {
        runs.push_back(args);
        if (works) {
            put(cwd / "dev_flash/vsh/etc/version.txt", "4.92");
        }
        return app::ElevatedRun{true, 127, 0};
    };
    const app::ConsoleSetup ps3{"rpcs3", emu / "rpcs3.exe", d.path / "bios/rpcs3", {}, {}};
    const auto missing = app::prepare_console(ps3, run, {});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().message.contains("PS3UPDAT.PUP"));
    CHECK(missing.error().message.contains("administrator"));
    CHECK(runs.empty());

    put(ps3.files / "PS3UPDAT.PUP", "x");
    works = false;
    CHECK_FALSE(app::prepare_console(ps3, run, {}).has_value());
    works = true;
    std::string stage;
    CHECK(app::prepare_console(ps3, run, [&](const std::string& s) { stage = s; }).has_value());
    CHECK_FALSE(stage.empty());
    CHECK(app::prepare_console(ps3, run, {}).has_value());
    REQUIRE(runs.size() == 2);
    CHECK(runs.back().starts_with(L"--headless --installfw \""));

    // Przerwana w połowie: pliki są, ale instalacja idzie od nowa.
    const app::RunIn cut = [&](const fs::path&, const std::wstring&, const fs::path& cwd) {
        put(cwd / "dev_flash/vsh/etc/version.txt", "niepelna");
        return app::ElevatedRun{true, 1, 0};
    };
    fs::remove_all(emu / "dev_flash");
    CHECK_FALSE(app::prepare_console(ps3, cut, {}).has_value());
    CHECK(app::prepare_console(ps3, run, {}).has_value());
    CHECK(text(emu / "dev_flash/vsh/etc/version.txt") == "4.92");
    CHECK(app::prepare_console(ps3, run, {}).has_value());
    REQUIRE(runs.size() == 3);

    const app::ConsoleSetup nsw{"eden", emu / "eden.exe", d.path / "bios/eden", {}, {}};
    put(nsw.files / "prod.keys", "klucze");
    REQUIRE(app::prepare_console(nsw, run, {}).has_value());
    CHECK(text(emu / "user/keys/prod.keys") == "klucze");
    CHECK(runs.size() == 3);

    CHECK(app::prepare_console({"dolphin", emu / "Dolphin.exe", d.path / "bios/all", {}, {}}, run, {})
              .has_value());
    CHECK(app::console_files_dir("xemu") == "xemu");
    CHECK(app::console_files_dir("pcsx2") == "all");
}

TEST_CASE("8-34: xemu dostaje pliki, pusty dysk gracza i nie pyta o nic", "[fast][client]") {
    const Folder d;
    const fs::path emu = d.path / "emu";
    put(emu / "xemu.exe", "x");
    const fs::path tools = d.path / "program";
    fs::create_directories(tools);
    fs::copy_file(ES_XBOX_DISK, tools / "xbox_hdd.qcow2.zip");
    fs::copy_file(ES_EXTRACT_EXE, tools / "es-extract.exe");
    for (const auto& dll : fs::directory_iterator(fs::path(ES_EXTRACT_EXE).parent_path())) {
        if (dll.path().extension() == ".dll") {
            fs::copy_file(dll.path(), tools / dll.path().filename());
        }
    }
    const app::ConsoleSetup s{"xemu", emu / "xemu.exe", d.path / "bios/xemu",
                              d.path / "zapisy/ala/dysk.qcow2", tools / "es-extract.exe"};
    put(s.files / "mcpx_1.0.bin", "a");
    CHECK(app::prepare_console(s, {}, {}).error().message.contains("Complex_4627.bin"));
    put(s.files / "Complex_4627.bin", "b");
    const auto ready = app::prepare_console(s, {}, {});
    INFO((ready ? std::string() : ready.error().message));
    REQUIRE(ready.has_value());
    CHECK(text(s.disk).starts_with("QFI"));
    put(s.disk, "zapisy gracza");
    REQUIRE(app::prepare_console(s, {}, {}).has_value());
    CHECK(text(s.disk) == "zapisy gracza");

    app::EmuLaunchRequest req;
    req.game_id = "emu:xbox:1";
    req.emulator_exe = s.emulator_exe;
    req.rom_path = d.path / "gra.iso";
    req.save_dir = d.path / "zapisy";
    req.state_dir = d.path / "stany";
    req.config_dir = d.path;
    req.bios_dir = s.files;
    req.console_disk = s.disk;
    const auto spec = app::prepare_emu_launch(req);
    REQUIRE(spec.has_value());
    const std::string toml = text(emu / "xemu.toml");  // obok programu = tryb przenośny
    CHECK(toml.contains("show_welcome = false"));
    CHECK(toml.contains("[general.updates]"));
    const auto& files = spec->session.at(emu / "xemu.toml");
    CHECK(files.at("sys.files|bootrom_path").value_or("").ends_with("bios/xemu/mcpx_1.0.bin\""));
    CHECK(files.at("sys.files|flashrom_path").value_or("").ends_with("bios/xemu/Complex_4627.bin\""));
    CHECK(files.at("sys.files|hdd_path").value_or("").ends_with("zapisy/ala/dysk.qcow2\""));
}
