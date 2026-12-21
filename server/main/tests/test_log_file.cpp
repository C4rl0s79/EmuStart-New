#include "es/srv/main/log_file.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <system_error>

using es::srv::main::LogTee;
using namespace std::chrono_literals;

namespace {

std::string read(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_log_test_" + std::to_string(std::random_device{}()));
    Dir() = default;
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("LogTee 5d-8: konsola bez zmian, plik z czasem linii, nowy plik po 24 h, stare zostaja",
          "[fast][main]") {
    Dir dir;
    std::ostringstream console;
    std::ostream stream(console.rdbuf());
    auto now = std::chrono::system_clock::time_point{} + 1'000'000h;
    std::filesystem::path first;
    {
        LogTee tee(stream, dir.path / "logs", [&now] { return now; });
        first = tee.file();
        REQUIRE_FALSE(first.empty());
        CHECK(first.filename().string() == LogTee::file_name(now));
        CHECK(first.filename().string().starts_with("es-server_"));
        CHECK(first.filename().string().ends_with(".log"));

        stream << "es-server: GOG 1: paczka" << " 10 chunkow\n";
        stream << "czesc ";
        now += 1s;
        stream << "linii\n";
        tee.note("nasluch 127.0.0.1:8443");
        CHECK(console.str() ==
              "es-server: GOG 1: paczka 10 chunkow\nczesc linii\n");  // `note` tylko do pliku

        now += LogTee::kRotate;
        stream << "po dobie\n";
        CHECK(tee.file() != first);
        CHECK(tee.file().filename().string() == LogTee::file_name(now));
        CHECK(read(tee.file()).ends_with(" po dobie\n"));
        CHECK(read(tee.file()).find("paczka") == std::string::npos);
    }
    CHECK(stream.rdbuf() == console.rdbuf());  // destruktor przywraca bufor
    const std::string old = read(first);
    CHECK(old.find(" es-server: GOG 1: paczka 10 chunkow\n") != std::string::npos);
    CHECK(old.find(" czesc linii\n") != std::string::npos);  // jedna linia, czas z jej początku
    CHECK(old.find(" nasluch 127.0.0.1:8443\n") != std::string::npos);
    CHECK(old.find("po dobie") == std::string::npos);
    CHECK(old.size() > 20);
    CHECK(old[4] == '-');  // RRRR-MM-DD GG:MM:SS na początku linii
    CHECK(old[19] == ' ');
}
