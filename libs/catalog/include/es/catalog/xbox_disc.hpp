#pragma once
// Kopia całej płyty z Xboxa (Redump) ma przed grą część wideo, której emulator nie potrzebuje.

#include <cstdint>
#include <istream>

namespace es::catalog {

// Bajt, od którego zaczyna się gra; 0 = obraz samej gry albo inna płyta.
[[nodiscard]] std::uint64_t xbox_game_start(std::istream& image);

}  // namespace es::catalog
