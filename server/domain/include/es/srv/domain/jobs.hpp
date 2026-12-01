#pragma once

// Reguły zadań serwera w tle (ADR 0016 „Dzielenie macierzy z innymi programami”): czysta logika bez I/O.
// Ponowienia po błędzie i bramka dysku (`DiskGate`) dostają czas i pomiary od wywołującego, więc testy
// sterują nimi bez zegara i bez dysku.

#include "es/srv/domain/account.hpp"

#include <cstdint>
#include <optional>

namespace es::srv::domain {

// Po tylu nieudanych próbach zadanie przechodzi w `failed` (decyzja administratora w panelu).
inline constexpr int kJobMaxAttempts = 8;

// Opóźnienie ponowienia po `attempts` nieudanych próbach (≥ 1): 30 s · 2^(attempts−1), najwyżej 6 h.
[[nodiscard]] UnixMs job_retry_delay_ms(int attempts) noexcept;

// Termin następnego uruchomienia zadania okresowego (ARCHITECTURE §5 `Scheduler`): ostatnie zakończenie +
// `interval_ms` ±10%. Gdy zadanie nie biegło nigdy albo termin już minął (np. po przestoju serwera): `now` +
// przesunięcie w oknie `startup_spread_ms`, żeby zaległe zadania nie ruszały naraz. `u` ∈ [0, 1) to losowość
// od wywołującego.
[[nodiscard]] UnixMs periodic_run_at(std::optional<UnixMs> last_finished, UnixMs interval_ms, UnixMs now,
                                     double u, UnixMs startup_spread_ms = 600'000) noexcept;

// Sterownik AIMD liczby równoległych odczytów zadania w tle (1–8; więcej niż jeden, bo macierz ma kilka
// dysków). Opóźnienie odczytu powyżej `slow_factor` × wartość bazowa → połowa odczytów; przy jednym → pauza
// na `pause_ms`. Opóźnienie w normie → +1 odczyt. Serwowanie klientom nigdy nie czeka na bramkę: to zadanie
// w tle czeka, dopóki trwają transfery klientów.
class DiskGate {
public:
    struct Limits {
        int min_reads = 1;
        int max_reads = 8;
        int slow_factor = 2;
        UnixMs pause_ms = 30'000;
    };

    DiskGate() = default;
    explicit DiskGate(Limits limits) noexcept : limits_(limits), reads_(limits.min_reads) {}

    // Pomiar jednej paczki: typowe opóźnienie odczytu w µs, zmierzone przy `reads()` odczytach naraz.
    void observe(std::int64_t latency_us, UnixMs now) noexcept;
    // Czy zadanie może zacząć następną paczkę.
    [[nodiscard]] bool may_start(UnixMs now, bool client_transfers_active) const noexcept;
    // Ile odczytów naraz w następnej paczce.
    [[nodiscard]] int reads() const noexcept { return reads_; }
    [[nodiscard]] std::int64_t baseline_us() const noexcept { return baseline_us_; }

private:
    Limits limits_;
    int reads_ = 1;
    // shortcut: wartość bazowa = najmniejsze widziane opóźnienie (odczyt z pamięci podręcznej zaniża ją, więc
    // bramka jest wtedy ostrożniejsza); okno ruchome, gdy pomiar na macierzy pokaże fałszywe pauzy.
    std::int64_t baseline_us_ = 0;
    UnixMs paused_until_ = 0;
};

}  // namespace es::srv::domain
