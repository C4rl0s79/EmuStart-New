#pragma once

// Podłączone pady (6b-22). Listę i przyciski padów spoza XInput podaje wątek UI (`GamepadInput`, SDL),
// czyta je wątek uruchomionej gry. Każdy pad jest na liście raz: XInput albo SDL.

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace es::cli::infra {

struct GamePad {
    bool xinput = true;
    int slot = 0;  // miejsce XInput 0–3
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
    std::string name;  // nazwa z SDL
    std::string id;    // stała tożsamość, niezależna od miejsca w Windows (`identify_pads`)
    friend bool operator==(const GamePad&, const GamePad&) = default;
};

void set_pads(std::vector<GamePad> pads);
void set_sdl_buttons(std::uint16_t mask) noexcept;

// Nadaje `id` (przed wywołaniem `id` = numer seryjny albo puste): rodzaj, model, numer seryjny. Jednakowe
// pady bez numeru dostają „#2”, „#3” według miejsca XInput: nie da się ich odróżnić inaczej.
void identify_pads(std::vector<GamePad>& pads);

// Kolejność ustawiona przez gracza (`id`), a za nią pady spoza listy: XInput według miejsca, potem SDL.
void set_pad_order(std::vector<std::string> ids);
[[nodiscard]] std::vector<GamePad> in_player_order(std::vector<GamePad> pads,
                                                   const std::vector<std::string>& order);
// Podłączone pady, pierwszy = gracz 1.
[[nodiscard]] std::vector<GamePad> player_pads();

// Kontrolery tak, jak numeruje je RetroArch: lista DirectInput (producent, produkt; pady XInput też na niej
// są) i modele, które mają interfejs XInput.
using ModelId = std::pair<std::uint16_t, std::uint16_t>;
struct GameControllers {
    std::vector<ModelId> dinput;
    std::set<ModelId> xinput;
};
[[nodiscard]] GameControllers game_controllers();

// Przyciski wszystkich padów razem (maska `XINPUT_GAMEPAD_*` i `kPadHome`), także bez fokusu.
[[nodiscard]] std::uint16_t pad_buttons();

}  // namespace es::cli::infra
