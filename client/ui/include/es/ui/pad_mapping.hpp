#pragma once

// Mapowanie pada na akcje interfejsu (ARCHITECTURE §5: pad → InputRouter): przyciski 1:1, drążek z martwą
// strefą i powtarzaniem jak klawisz przytrzymany. Bez SDL i Qt, żeby dało się to przetestować wszędzie.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace es::ui {

enum class PadButton { a, b, x, y, back, start, lb, rb, lt, rt, up, down, left, right };
enum class PadAction {
    up,
    down,
    left,
    right,
    accept,
    back,
    prev,
    next,
    menu,
    zoom_out,
    zoom_in,
    options,
    preview
};

[[nodiscard]] constexpr std::optional<PadAction> action_of(PadButton b) noexcept {
    switch (b) {
        case PadButton::a:
            return PadAction::accept;
        case PadButton::b:
        case PadButton::back:
            return PadAction::back;
        case PadButton::start:
            return PadAction::menu;
        case PadButton::lb:
            return PadAction::prev;
        case PadButton::rb:
            return PadAction::next;
        case PadButton::up:
            return PadAction::up;
        case PadButton::down:
            return PadAction::down;
        case PadButton::left:
            return PadAction::left;
        case PadButton::right:
            return PadAction::right;
        case PadButton::lt:
            return PadAction::zoom_out;
        case PadButton::rt:
            return PadAction::zoom_in;
        case PadButton::x:
            return PadAction::options;
        case PadButton::y:
            return PadAction::preview;
    }
    return std::nullopt;
}

// Spust (0…32767) jako przycisk: true raz, przy wciśnięciu. Osobny próg puszczenia, żeby drżenie osi nie
// klikało.
class TriggerPress {
public:
    [[nodiscard]] constexpr bool update(std::int16_t value) noexcept {
        const bool before = down_;
        down_ = value > (down_ ? 8000 : 16000);
        return down_ && !before;
    }

private:
    bool down_ = false;
};

// Prawy drążek przewija tekst: −1…1, im mocniej wychylony, tym szybciej.
[[nodiscard]] constexpr double scroll_of(std::int16_t value) noexcept {
    constexpr int kDead = 8000;
    const int v = value;
    const int size = (v < 0 ? -v : v) - kDead;
    return size <= 0 ? 0.0 : (v < 0 ? -1.0 : 1.0) * std::min(1.0, size / double{32767 - kDead});
}

// Kierunek z drążka albo krzyżaka: od razu, potem po `kDelay` powtarzanie coraz szybciej, od `kRepeat` do
// `kFastest` (6b-18). Ruch po przekątnej wybiera oś o większym wychyleniu.
class StickRepeat {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::int16_t kDeadzone = 16000;  // ~50% wychylenia
    static constexpr std::chrono::milliseconds kDelay{400};
    static constexpr std::chrono::milliseconds kRepeat{120};
    static constexpr std::chrono::milliseconds kFastest{33};

    // Akcja do wysłania w tej chwili (wychylenie `x`, `y` w zakresie SDL −32768…32767, `y` dodatnie w dół).
    [[nodiscard]] std::optional<PadAction> update(std::int16_t x, std::int16_t y,
                                                  Clock::time_point now) noexcept {
        const int ax = x < 0 ? -x : x;
        const int ay = y < 0 ? -y : y;
        std::optional<PadAction> dir;
        if (ax >= kDeadzone || ay >= kDeadzone) {
            dir = ax >= ay ? (x < 0 ? PadAction::left : PadAction::right)
                           : (y < 0 ? PadAction::up : PadAction::down);
        }
        if (dir != held_) {
            held_ = dir;
            next_ = now + kDelay;
            step_ = kRepeat;
            return dir;
        }
        if (held_ && now >= next_) {
            next_ = now + step_;
            step_ = std::max(kFastest, step_ * 4 / 5);
            return held_;
        }
        return std::nullopt;
    }

private:
    std::optional<PadAction> held_;
    Clock::time_point next_{};
    std::chrono::milliseconds step_{kRepeat};
};

}  // namespace es::ui
