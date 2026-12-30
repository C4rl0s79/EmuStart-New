#include "es/cli/app/device_folders.hpp"
#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>
#include <process.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace app = es::cli::app;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("es_device_folders_" + std::to_string(_getpid()));
    TempDir() {
        fs::remove_all(path);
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
};

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string text_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("A2-3: BIOS dopisuje tylko brakujace pliki", "[fast][client]") {
    const TempDir t;
    put(t.path / "bios" / "scph.bin", "nasz");
    put(t.path / "bios" / "dc" / "boot.bin", "dc");
    put(t.path / "system" / "scph.bin", "gracza");
    put(t.path / "system" / "dc" / "boot.bin.es-part", "dluzsza reszta po przerwaniu");
    const auto first = app::add_missing_files(t.path / "bios", t.path / "system", {});
    REQUIRE(first.has_value());
    CHECK(*first == 1);
    CHECK(text_of(t.path / "system" / "scph.bin") == "gracza");
    CHECK(text_of(t.path / "system" / "dc" / "boot.bin") == "dc");
    CHECK(app::add_missing_files(t.path / "bios", t.path / "system", {}) == std::size_t{0});
    CHECK_FALSE(fs::exists(t.path / "system" / "dc" / "boot.bin.es-part"));
    CHECK(app::add_missing_files(t.path / "brak", t.path / "system", {}) == std::size_t{0});
    // Plik w miejscu folderu: czytelny blad, nic nie znika.
    put(t.path / "zly", "x");
    CHECK_FALSE(app::add_missing_files(t.path / "bios", t.path / "zly", {}).has_value());
    CHECK(text_of(t.path / "zly") == "x");
}

TEST_CASE("A2-3: folder PS2 i lista folderow bez miejsc zamknietych przez system", "[fast][client]") {
    const TempDir t;
    const fs::path root = t.path / "pamiec";
    fs::create_directories(root / "Android" / "data" / "com.armsx2" / "files" / "memcards");
    fs::create_directories(root / "Duck" / "memcards");
    CHECK(app::find_ps2_dir(root).empty());
    fs::create_directories(root / "Emu" / "Armsx2" / "memcards");
    CHECK(app::find_ps2_dir(root) == root / "Emu" / "Armsx2");
    CHECK(app::find_ps2_dir(root, root / "Emu").empty());

    const std::vector<fs::path> roots{root};
    const auto top = app::list_folders(roots, root);
    CHECK(top.parent.empty());
    CHECK(top.folders ==
          std::vector<std::string>{es::common::utf8_of(root / "Duck"), es::common::utf8_of(root / "Emu")});
    CHECK(app::list_folders(roots, root / "Emu").parent == es::common::utf8_of(root));
    for (const fs::path& outside : {fs::path(), t.path, root / ".." / "obok"}) {
        const auto start = app::list_folders(roots, outside);
        CHECK(start.path.empty());
        CHECK(start.folders == std::vector<std::string>{es::common::utf8_of(root)});
    }
}
