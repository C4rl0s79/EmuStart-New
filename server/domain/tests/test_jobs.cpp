// Reguły zadań w tle: opóźnienia ponowień i bramka dysku AIMD (ADR 0016).
#include "es/srv/domain/jobs.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::domain;

TEST_CASE("Zadania: opoznienie ponowienia rosnie wykladniczo do 6 h", "[fast][jobs]") {
    CHECK(job_retry_delay_ms(1) == 30'000);
    CHECK(job_retry_delay_ms(2) == 60'000);
    CHECK(job_retry_delay_ms(5) == 480'000);
    CHECK(job_retry_delay_ms(kJobMaxAttempts) > job_retry_delay_ms(kJobMaxAttempts - 1));
    CHECK(job_retry_delay_ms(30) == 6LL * 60 * 60 * 1000);
    CHECK(job_retry_delay_ms(0) == 30'000);
}

TEST_CASE("DiskGate: wolny dysk zmniejsza odczyty o polowe az do pauzy, szybki dodaje po jednym",
          "[fast][jobs]") {
    DiskGate gate;
    CHECK(gate.reads() == 1);
    CHECK(gate.may_start(0, false));

    for (int i = 0; i < 20; ++i) {
        gate.observe(1'000, 0);
    }
    CHECK(gate.reads() == 8);  // górna granica
    CHECK(gate.baseline_us() == 1'000);

    gate.observe(5'000, 100);
    CHECK(gate.reads() == 4);
    gate.observe(5'000, 100);
    gate.observe(5'000, 100);
    CHECK(gate.reads() == 1);
    CHECK(gate.may_start(100, false));  // pauza dopiero po spowolnieniu przy jednym odczycie

    gate.observe(5'000, 100);
    CHECK(gate.reads() == 1);
    CHECK_FALSE(gate.may_start(100, false));
    CHECK_FALSE(gate.may_start(100 + 29'999, false));
    CHECK(gate.may_start(100 + 30'000, false));

    gate.observe(1'500, 40'000);  // w normie (≤ 2 × bazowa)
    CHECK(gate.reads() == 2);
}

TEST_CASE("DiskGate: transfery klientow wstrzymuja zadanie w tle, pomiar zerowy jest ignorowany",
          "[fast][jobs]") {
    DiskGate gate;
    CHECK_FALSE(gate.may_start(0, true));
    gate.observe(0, 0);
    gate.observe(-5, 0);
    CHECK(gate.baseline_us() == 0);
    CHECK(gate.reads() == 1);
}
