#include "es/cli/infra/pads.hpp"

#include "es/cli/infra/game_window.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

namespace es::cli::infra {

namespace {

struct Shared {
    std::mutex mu;
    std::vector<GamePad> pads;
    std::atomic<std::uint16_t> sdl_buttons{0};
};

Shared& shared() {
    static Shared s;
    return s;
}

}  // namespace

void set_pads(std::vector<GamePad> pads) {
    const std::lock_guard lock(shared().mu);
    shared().pads = std::move(pads);
}

void set_sdl_buttons(std::uint16_t mask) noexcept {
    shared().sdl_buttons = mask;
}

GamePad first_pad(const std::vector<GamePad>& pads) {
    const auto it = std::ranges::min_element(
        pads, {}, [](const GamePad& p) { return std::pair(!p.xinput, p.xinput ? p.slot : 0); });
    return it == pads.end() ? GamePad{} : *it;
}

GamePad player_pad() {
    const std::lock_guard lock(shared().mu);
    return first_pad(shared().pads);
}

std::uint16_t pad_buttons() {
    return static_cast<std::uint16_t>(xinput_buttons() | shared().sdl_buttons);
}

}  // namespace es::cli::infra
