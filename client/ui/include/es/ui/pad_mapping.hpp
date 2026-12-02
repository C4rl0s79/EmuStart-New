#pragma once

// Mapowanie pada na akcje interfejsu (ARCHITECTURE §5: pad → InputRouter): przyciski 1:1, drążek z martwą
// strefą i powtarzaniem jak klawisz przytrzymany. Bez SDL i Qt, żeby dało się to przetestować wszędzie.

#include <chrono>
#include <cstdint>
#include <optional>

namespace es::ui {

enum class PadButton { a, b, x, y, back, start, lb, rb, up, down, left, right };
enum class PadAction { up, down, left, right, accept, back, prev, next, menu };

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
        case PadButton::x:
        case PadButton::y:
            return std::nullopt;  // bez znaczenia w 4f; akcje dodatkowe później
    }
    return std::nullopt;
}

// Lewy drążek jako krzyżak: kierunek po przekroczeniu martwej strefy, potem powtarzanie po `delay` co
// `repeat`. Ruch po przekątnej wybiera oś o większym wychyleniu.
class StickRepeat {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::int16_t kDeadzone = 16000;  // ~50% wychylenia
    static constexpr std::chrono::milliseconds kDelay{400};
    static constexpr std::chrono::milliseconds kRepeat{120};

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
            return dir;
        }
        if (held_ && now >= next_) {
            next_ = now + kRepeat;
            return held_;
        }
        return std::nullopt;
    }

private:
    std::optional<PadAction> held_;
    Clock::time_point next_{};
};

}  // namespace es::ui
