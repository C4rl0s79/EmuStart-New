// Czas do końca zadania: tempo z okna, za mało danych, cofnięty postęp.
#include "es/cli/app/eta.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using es::cli::app::Eta;

TEST_CASE("Eta: tempo z okna, brak danych i cofniety postep", "[fast][client]") {
    Eta eta(10.0);
    CHECK_FALSE(eta.update(0.0, 0, 100).has_value());
    CHECK_FALSE(eta.update(1.0, 10, 100).has_value());  // < 2 s danych
    const auto e = eta.update(2.0, 20, 100);            // 10/s → 80 zostało
    REQUIRE(e.has_value());
    CHECK(*e == Catch::Approx(8.0));
    // Okno 10 s: stare tempo wypada, liczy się nowe (5/s).
    for (int t = 3; t <= 20; ++t) {
        (void)eta.update(t, 20 + (t - 2) * 5.0, 1000);
    }
    CHECK(*eta.update(21.0, 115, 1000) == Catch::Approx(177.0));
    CHECK_FALSE(eta.update(22.0, 5, 1000).has_value());  // cofnięty postęp: od nowa
    CHECK_FALSE(eta.update(23.0, 5, 0).has_value());     // nieznana całość
}
