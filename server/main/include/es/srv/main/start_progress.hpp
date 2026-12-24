#pragma once

// Postęp kroku przy starcie (7-19), zanim ruszy linia stanu serwera: odświeżana linia w konsoli.

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <thread>

namespace es::srv::main {

struct StepState {
    std::string_view name;
    std::uint64_t done = 0;
    std::uint64_t total = 0;  // 0 = nieznane, wtedy tylko czas trwania
};

// „kopia bazy: 394 z 938 MB, pozostało ok. 12 min”.
[[nodiscard]] std::string step_text(const StepState& state, std::chrono::seconds elapsed);

// Czas życia obiektu = czas kroku. Gdy wyjście nie jest konsolą, nic nie wypisuje.
class StartProgress {
public:
    explicit StartProgress(std::function<StepState()> state);
    StartProgress(const StartProgress&) = delete;
    StartProgress& operator=(const StartProgress&) = delete;
    StartProgress(StartProgress&&) = delete;
    StartProgress& operator=(StartProgress&&) = delete;
    ~StartProgress() = default;  // jthread: zatrzymanie i dołączenie

private:
    std::jthread thread_;
};

}  // namespace es::srv::main
