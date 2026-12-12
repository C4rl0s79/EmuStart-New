#pragma once

// Czas do końca długiej pracy (wymóg: każde zadanie pokazuje postęp i ETA): tempo z ostatnich `window`
// sekund, żeby chwilowy zastój albo przyspieszenie nie skakały wynikiem. Bez Qt; czas podaje wołający
// (testy).

#include <deque>
#include <optional>
#include <utility>

namespace es::cli::app {

class Eta {
public:
    explicit Eta(double window_s = 15.0) noexcept : window_(window_s) {}

    void reset() noexcept { samples_.clear(); }
    // Sekundy do końca albo nullopt: za mało danych (< 2 s), brak postępu, nieznana całość.
    [[nodiscard]] std::optional<double> update(double now_s, double done, double total);

private:
    double window_;
    std::deque<std::pair<double, double>> samples_;  // (czas, zrobione)
};

}  // namespace es::cli::app
