#pragma once

// Pad i okno działającej gry (6b-21): XInput czytany bez fokusu, skróty klawiszowe wysyłane do okna gry,
// zamknięcie okna. Port `xinput.py` i `winutil.py` z EmustartNXT.

#include <cstdint>
#include <string_view>
#include <vector>

namespace es::cli::infra {

// Home (Guide, logo Xbox): brak w oficjalnym nagłówku XInput, wartość jak w SDL i RetroArchu.
inline constexpr std::uint16_t kPadHome = 0x0400;

// Przyciski wszystkich padów XInput razem (maska `XINPUT_GAMEPAD_*` i `kPadHome`).
[[nodiscard]] std::uint16_t xinput_buttons();

using ProcessIds = std::vector<std::uint32_t>;

// Czy aktywne okno należy do jednego z procesów.
[[nodiscard]] bool has_foreground(const ProcessIds& pids);
// Największe widoczne okno procesów na wierzch, z fokusem.
void bring_to_front(const ProcessIds& pids);
// WM_CLOSE do widocznych okien procesów.
void close_windows(const ProcessIds& pids);

// Klawisze oddzielone „+”: `F2`, `CTRL+F11`; nieznana nazwa = nic. `key_state` tylko wciska albo tylko
// puszcza.
[[nodiscard]] bool known_key(std::string_view name);
void send_keys(std::string_view combo);
void key_state(std::string_view combo, bool down);

// Polecenie do działającego RetroArcha (`network_cmd_enable`), tylko na tym komputerze.
inline constexpr std::uint16_t kRetroarchPort = 55355;
void retroarch_command(std::string_view command);

}  // namespace es::cli::infra
