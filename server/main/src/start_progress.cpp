#include "es/srv/main/start_progress.hpp"

#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace es::srv::main {

std::string step_text(const StepState& state, std::chrono::seconds elapsed) {
    std::string out(state.name);
    const auto spent = [&] { return ", trwa " + std::to_string(elapsed.count()) + " s"; };
    if (state.total == 0) {
        return out + spent();
    }
    const std::uint64_t done = std::min(state.done, state.total);
    out += ": " + std::to_string(done >> 20U) + " z " + std::to_string(state.total >> 20U) + " MB";
    if (done == 0 || elapsed < std::chrono::seconds(3)) {
        return out + spent();
    }
    const auto left =
        static_cast<std::int64_t>(static_cast<double>(elapsed.count()) *
                                  static_cast<double>(state.total - done) / static_cast<double>(done));
    return out + ", pozostało ok. " +
           (left < 60 ? std::to_string(left) + " s" : std::to_string((left + 59) / 60) + " min");
}

StartProgress::StartProgress(std::function<StepState()> state) {
#ifdef _WIN32
    DWORD mode = 0;
    if (GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) == 0) {
        return;
    }
#endif
    thread_ = std::jthread([state = std::move(state)](const std::stop_token& stop) {
        const auto begin = std::chrono::steady_clock::now();
        std::string_view name;
        auto step_begin = begin;
        std::size_t last = 0;
        std::mutex mu;
        std::condition_variable_any cv;
        std::unique_lock lock(mu);
        while (!cv.wait_for(lock, stop, std::chrono::seconds(1), [&] { return stop.stop_requested(); })) {
            const StepState now = state();
            const auto at = std::chrono::steady_clock::now();
            if (now.name != name) {
                name = now.name;
                step_begin = last == 0 ? begin : at;
            }
            std::string line =
                step_text(now, std::chrono::duration_cast<std::chrono::seconds>(at - step_begin));
            const std::size_t size = line.size();
            line.append(last > size ? last - size : 0, ' ');  // zaciera dłuższą poprzednią linię
            last = size;
            std::cout << '\r' << line << std::flush;
        }
        if (last > 0) {
            std::cout << '\n' << std::flush;
        }
    });
}

}  // namespace es::srv::main
