#pragma once

// Miejsce okna Decka w kolejności okien (8-14): tuż nad pulpitem, pod oknami programów. Bez Qt i WinAPI.
// HWND_BOTTOM się nie nadaje: bywa pod warstwą pulpitu, więc okno znika z oczu.

#include <cstdint>
#include <span>

namespace es::ui {

struct TopWindow {
    std::uintptr_t id = 0;
    bool desktop = false;  // Progman albo WorkerW
    bool visible = false;
};

struct DeckPlace {
    enum class Kind : std::uint8_t { none, stay, top, below };
    Kind kind = Kind::none;
    std::uintptr_t after = 0;  // `below`: okno, pod którym ma stanąć
};

// `order`: okna od góry. Pulpit leży nad oknem `own` albo okna nie ma na liście.
[[nodiscard]] constexpr bool under_desktop(std::span<const TopWindow> order, std::uintptr_t own) {
    for (const TopWindow& w : order) {
        if (w.id == own) {
            return false;
        }
        if (w.desktop && w.visible) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr DeckPlace deck_place(std::span<const TopWindow> order, std::uintptr_t own) {
    const TopWindow* above = nullptr;
    for (const TopWindow& w : order) {
        if (w.desktop && w.visible) {
            using enum DeckPlace::Kind;
            return above == nullptr   ? DeckPlace{top}
                   : above->id == own ? DeckPlace{stay}
                                      : DeckPlace{below, above->id};
        }
        above = &w;
    }
    return {};
}

}  // namespace es::ui
