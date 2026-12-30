// Klient przenośny (ADR 0014): wybór <root> i device.bin w DPAPI.
#include "es/cli/infra/device_file.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <cstdlib>
#include <fstream>
#include <random>
// po windows.h
#include <dpapi.h>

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

// Plik zapisany przez wersje do 0.1.997: własne wywołanie DPAPI, ta sama entropia i ten sam nagłówek.
TEST_CASE("Klient: device.bin ze starszej wersji nadal sie otwiera", "[fast][client]") {
    const auto file = std::filesystem::temp_directory_path() /
                      ("es-device-" + std::to_string(GetCurrentProcessId()) + ".bin");
    std::string secret =
        R"({"device_token":"t0k3n","spki_sha256":"ab","host":"dom","endpoints":[{"host":"dom","port":8443,"ca":true}]})";
    std::string entropy = "srv-1:7";
    DATA_BLOB in{static_cast<DWORD>(secret.size()), reinterpret_cast<BYTE*>(secret.data())};     // NOLINT
    DATA_BLOB ent{static_cast<DWORD>(entropy.size()), reinterpret_cast<BYTE*>(entropy.data())};  // NOLINT
    DATA_BLOB out{};
    REQUIRE(CryptProtectData(&in, L"EmuStart device", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                             &out) != 0);
    {
        std::ofstream f(file, std::ios::binary);
        f << R"({"format":"es-device-v1","server_id":"srv-1","device_id":7})" << '\n';
        f.write(reinterpret_cast<const char*>(out.pbData),
                static_cast<std::streamsize>(out.cbData));  // NOLINT
    }
    LocalFree(out.pbData);
    const auto id = es::cli::infra::load_device(file);
    std::error_code ec;
    std::filesystem::remove(file, ec);
    REQUIRE(id.has_value());
    CHECK(id->device_token == "t0k3n");
    REQUIRE(id->endpoints.size() == 1);
    CHECK(id->endpoints.front().ca);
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
