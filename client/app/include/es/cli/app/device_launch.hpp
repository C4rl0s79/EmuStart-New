#pragma once

// Android: gry otwierają emulatory zainstalowane w systemie, nie nasze pakiety (A3).

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace es::cli::app {

struct DeviceGame {
    std::string family;     // `retroarch` albo `armsx2`
    std::string core;       // nazwa rdzenia RetroArcha na Androidzie
    std::string save_core;  // folder zapisów rdzenia, ten sam co na komputerze
    std::filesystem::path rom;
    std::filesystem::path config;  // ustawienia gracza dla RetroArcha
};

// Emulator i rdzeń gry na tym urządzeniu; błąd = system bez emulatora na Androidzie.
[[nodiscard]] ClientResult<DeviceGame> device_game(const api::RuntimeResolution& runtime);

// Kopiuje zapisy gry `stem` z folderu RetroArcha (`saves` i `states`) do `to`. Oryginały zostają. Podfoldery:
// tylko rdzenia, a dla zapisów z gry także systemu. `as` zastępuje `stem` w nazwach. Wynik: ile plików.
[[nodiscard]] ClientResult<std::size_t> copy_own_saves(const std::filesystem::path& retroarch,
                                                       const std::string& core, const std::string& system,
                                                       const std::string& stem,
                                                       const std::filesystem::path& to,
                                                       const std::string& as);

// Plik ustawień gracza: to, co zmienił w RetroArchu, ustawienia startu i dołączony plik `original`.
// RetroArch zapisuje w nim tylko zmiany, więc `original` zostaje nietknięty.
[[nodiscard]] ClientResult<void> write_player_config(const std::filesystem::path& file,
                                                     const std::string& original,
                                                     const std::map<std::string, std::string>& launch = {});

struct DeviceEmulators {
    // Pakiet zainstalowanego emulatora; pusty = nie ma go.
    std::function<std::string(const std::string& family)> find;
    // Otwiera grę i wraca, gdy gracz wróci do programu.
    std::function<std::expected<void, std::string>(const DeviceGame& game)> play;
};
// Ustawiane raz przy starcie programu; puste poza Androidem.
[[nodiscard]] DeviceEmulators& device_emulators();

}  // namespace es::cli::app
