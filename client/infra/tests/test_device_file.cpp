// Klient przenośny (ADR 0014): wybór <root> i device.bin w DPAPI.
#include "es/cli/infra/device_file.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <random>

using namespace es::cli::infra;
namespace fs = std::filesystem;

namespace {

struct Dir {
    fs::path path = fs::temp_directory_path() / ("es_cli_test_" + std::to_string(std::random_device{}()));
    Dir() { fs::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

DeviceIdentity sample() {
    return DeviceIdentity{std::string(32, 'a'),
                          7,
                          "esd_" + std::string(43, 'T'),
                          std::string(64, 'b'),
                          "emustart.lan",
                          {{"192.168.1.10", 8443}, {"100.64.1.2", 8443}}};
}

}  // namespace

TEST_CASE("Klient: katalog <root> - systemowe, sieciowe i wzgledne odrzucone", "[fast][client]") {
    const Dir dir;
    const auto ok = ClientRoot::open(dir.path / "EmuStart");
    INFO((ok ? std::string() : ok.error().message));
    REQUIRE(ok.has_value());
    CHECK(fs::exists(ok->data()));
    CHECK(ok->device_file() == dir.path / "EmuStart" / "data" / "device.bin");

    CHECK(ClientRoot::open("EmuStart").error().code == RootErrc::not_absolute);
    CHECK(ClientRoot::open(LR"(\\serwer\udzial\EmuStart)").error().code == RootErrc::network_share);
    const fs::path windows = std::getenv("SystemRoot");  // NOLINT(concurrency-mt-unsafe)
    CHECK(ClientRoot::open(windows / "EmuStart").error().code == RootErrc::system_location);
    const fs::path programs = std::getenv("ProgramFiles");  // NOLINT(concurrency-mt-unsafe)
    CHECK(ClientRoot::open(programs / "EmuStart").error().code == RootErrc::system_location);
    const std::string drive = std::getenv("SystemDrive");  // NOLINT(concurrency-mt-unsafe)
    CHECK(ClientRoot::open(drive + "\\").error().code == RootErrc::system_location);
}

TEST_CASE("Klient: device.bin - round-trip, token nie lezy jawnie, plik zmieniony to obcy",
          "[fast][client]") {
    const Dir dir;
    const fs::path file = dir.path / "device.bin";
    CHECK(load_device(file).error().code == DeviceFileErrc::missing);
    const DeviceIdentity id = sample();
    REQUIRE(save_device(file, id).has_value());
    CHECK(load_device(file).value() == id);

    std::ifstream in(file, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    CHECK(raw.find(id.device_token) == std::string::npos);
    CHECK(raw.find(id.spki_sha256) == std::string::npos);

    // Inny device_id w nagłówku = inna entropia DPAPI: odszyfrowanie się nie udaje (jak plik z innego konta).
    std::string swapped = raw;
    swapped.replace(swapped.find("\"device_id\":7"), 13, "\"device_id\":8");
    std::ofstream(file, std::ios::binary | std::ios::trunc) << swapped;
    CHECK(load_device(file).error().code == DeviceFileErrc::foreign);

    std::string flipped = raw;
    flipped.back() = static_cast<char>(flipped.back() ^ 0x55);
    std::ofstream(file, std::ios::binary | std::ios::trunc) << flipped;
    CHECK(load_device(file).error().code == DeviceFileErrc::foreign);

    std::ofstream(file, std::ios::binary | std::ios::trunc) << "smieci";
    CHECK(load_device(file).error().code == DeviceFileErrc::invalid);
}
