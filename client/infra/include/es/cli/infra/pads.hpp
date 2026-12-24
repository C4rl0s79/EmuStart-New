#pragma once

// Podłączone pady (6b-22). Listę i przyciski padów spoza XInput podaje wątek UI (`GamepadInput`, SDL),
// czyta je wątek uruchomionej gry. Każdy pad jest na liście raz: XInput albo SDL.

#include <cstdint>
#include <string>
#include <vector>

namespace es::cli::infra {

struct GamePad {
    bool xinput = true;
    int slot = 0;  // miejsce XInput 0–3
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
    std::string name;  // nazwa z SDL
    friend bool operator==(const GamePad&, const GamePad&) = default;
};

void set_pads(std::vector<GamePad> pads);
void set_sdl_buttons(std::uint16_t mask) noexcept;

// shortcut: bez listy gracza (ekran „Pady”, krok 2) gra najniższe miejsce XInput, a bez niego pierwszy pad
// SDL.
[[nodiscard]] GamePad first_pad(const std::vector<GamePad>& pads);
[[nodiscard]] GamePad player_pad();

// Przyciski wszystkich padów razem (maska `XINPUT_GAMEPAD_*` i `kPadHome`), także bez fokusu.
[[nodiscard]] std::uint16_t pad_buttons();

}  // namespace es::cli::infra
