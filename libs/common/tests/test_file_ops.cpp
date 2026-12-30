#include "es/common/file_ops.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <random>

namespace fs = std::filesystem;
using namespace es::common;

TEST_CASE("common.file_ops.stamp_and_move", "[common]") {
    const fs::path dir =
        fs::temp_directory_path() / ("es-file-ops-" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    const fs::path a = dir / "a.txt";
    const fs::path b = dir / "b.txt";
    std::ofstream(a, std::ios::binary) << "nowe";
    std::ofstream(b, std::ios::binary) << "stare dane";

    CHECK_FALSE(link_state(dir / "brak").has_value());
    CHECK(link_state(a) == false);
    CHECK_FALSE(file_stamp(dir / "brak").has_value());
    CHECK(file_stamp(dir)->directory);

    const auto ticks = static_cast<std::uint64_t>(kTicksTo1970) + 17'000'000'000'000'000U;
    REQUIRE(set_file_ticks(a, ticks));
    CHECK(file_stamp(a) == FileStamp{4, ticks, false});

    CHECK_FALSE(move_durable(a, b));
    CHECK_FALSE(fs::exists(a));
    CHECK(file_stamp(b) == FileStamp{4, ticks, false});
    CHECK(move_durable(a, b));  // nie ma czego przenieść: błąd, a cel zostaje
    CHECK(file_stamp(b)->size == 4);
    fs::remove_all(dir);
}

TEST_CASE("common.file_ops.lower_case", "[common]") {
    CHECK(lower_case(L"Zażółć GĘŚLĄ Ä 12") == L"zażółć gęślą ä 12");
}
