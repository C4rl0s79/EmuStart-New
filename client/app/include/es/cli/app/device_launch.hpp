#pragma once

// Android: gry otwierają emulatory zainstalowane w systemie, nie nasze pakiety (A3).

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace es::cli::app {

struct DeviceGame {
    std::string family;  // `retroarch` albo `armsx2`
    std::string core;    // nazwa rdzenia RetroArcha na Androidzie
    std::filesystem::path rom;
    std::filesystem::path config;  // ustawienia gracza dla RetroArcha
};

// Emulator i rdzeń gry na tym urządzeniu; błąd = system bez emulatora na Androidzie.
[[nodiscard]] ClientResult<DeviceGame> device_game(const api::RuntimeResolution& runtime);

// Plik ustawień gracza: to, co zmienił w RetroArchu, ustawienia startu i dołączony plik `original`.
// RetroArch zapisuje w nim tylko zmiany, więc `original` zostaje nietknięty.
[[nodiscard]] ClientResult<void> write_player_config(const std::filesystem::path& file,
                                                     const std::string& original);

struct DeviceEmulators {
    // Pakiet zainstalowanego emulatora; pusty = nie ma go.
    std::function<std::string(const std::string& family)> find;
    // Otwiera grę i wraca, gdy gracz wróci do programu.
    std::function<std::expected<void, std::string>(const DeviceGame& game)> play;
};
// Ustawiane raz przy starcie programu; puste poza Androidem.
[[nodiscard]] DeviceEmulators& device_emulators();

}  // namespace es::cli::app
