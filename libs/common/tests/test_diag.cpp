#include "es/common/diag.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace diag = es::common::diag;
using namespace std::chrono_literals;

TEST_CASE("7-18: diagnostyka pisze tylko w trakcie sesji i zaslania sekrety", "[fast][common]") {
    std::vector<std::string> got;
    diag::line("przed");
    CHECK_FALSE(diag::on());
    {
        const diag::Session session([&](std::string_view s) { got.emplace_back(s); }, 1h);
        CHECK(diag::on());
        diag::line("GET /x access_token=tajne");
    }
    diag::line("po");
    REQUIRE(got.size() == 1);
    CHECK(got[0].find("tajne") == std::string::npos);
    CHECK(got[0].starts_with("GET /x"));
}

TEST_CASE("7-18: jeden wpis to jedna krotka linia", "[fast][common]") {
    std::string got;
    const diag::Session session([&](std::string_view s) { got = s; }, 1h);
    diag::line("a\nb\r\x1b" + std::string(100'000, '-'));
    CHECK(got.starts_with("a b  -"));
    CHECK(got.size() <= 1000);
}

TEST_CASE("7-18: zuzycie pamieci zapisywane co okres", "[fast][common]") {
    std::mutex mutex;
    std::string got;
    {
        const diag::Session session(
            [&](std::string_view s) {
                const std::scoped_lock lock(mutex);
                got = s;
            },
            10ms);
        for (int i = 0; i < 500; ++i) {
            std::this_thread::sleep_for(10ms);
            const std::scoped_lock lock(mutex);
            if (!got.empty()) {
                break;
            }
        }
    }
    CHECK(got.starts_with("zużycie: "));
}

TEST_CASE("7-18: adres bez zapytania i podpisow", "[fast][common]") {
    CHECK(diag::address("https://cdn.example/a/b.png?key=1") == "https://cdn.example/a/b.png");
    CHECK(diag::address("https://cdn.example/token=nva=1~dirs=2/a/b.bin") == "https://cdn.example/…/a/b.bin");
    CHECK(diag::address("/api/v1/info") == "/api/v1/info");
    CHECK(diag::amount(500, 3) == "500 B w 3 ms");
    CHECK(diag::amount(2'000'000, 1000) == "2.0 MB w 1000 ms (2.0 MB/s)");
}

TEST_CASE("7-18: plik diagnostyki ma limit i jeden poprzedni", "[fast][common]") {
    const auto dir =
        std::filesystem::temp_directory_path() /
        ("es-diag-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = dir / "logs" / "d.log";
    {
        const auto sink = diag::file_sink(file, 200);
        for (int i = 0; i < 20; ++i) {
            sink("linia " + std::to_string(i));
        }
    }
    auto old = file;
    old += ".1";
    CHECK(std::filesystem::file_size(file) <= 200);
    CHECK(std::filesystem::file_size(old) <= 200);
    {
        std::ifstream in(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        CHECK(text.ends_with("linia 19\n"));
    }
    std::filesystem::remove_all(dir);
}
