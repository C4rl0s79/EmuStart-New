#include "es/srv/main/start_progress.hpp"

#include <catch2/catch_test_macros.hpp>

using es::srv::main::step_text;
using namespace std::chrono_literals;

TEST_CASE("7-19: tekst postepu startu", "[fast][server]") {
    constexpr std::uint64_t kMb = 1U << 20U;
    CHECK(step_text({"sprawdzanie kopii", 0, 0}, 7s) == "sprawdzanie kopii, trwa 7 s");
    CHECK(step_text({"kopia bazy", 0, 900 * kMb}, 9s) == "kopia bazy: 0 z 900 MB, trwa 9 s");
    CHECK(step_text({"kopia bazy", 300 * kMb, 900 * kMb}, 10s) ==
          "kopia bazy: 300 z 900 MB, pozostało ok. 20 s");
    CHECK(step_text({"kopia bazy", 100 * kMb, 900 * kMb}, 100s) ==
          "kopia bazy: 100 z 900 MB, pozostało ok. 14 min");
    CHECK(step_text({"kopia bazy", 950 * kMb, 900 * kMb}, 10s) ==
          "kopia bazy: 900 z 900 MB, pozostało ok. 0 s");
}
