#pragma once

// Android: gry otwierają emulatory zainstalowane w systemie, nie nasze pakiety (A3).

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

struct DeviceGame {
    std::string family;     // `retroarch` albo `armsx2`
    std::string core;       // nazwa rdzenia RetroArcha na Androidzie
    std::string save_core;  // folder zapisów rdzenia, ten sam co na komputerze
    std::filesystem::path rom;
    std::filesystem::path config;  // ustawienia gracza dla RetroArcha
    bool fresh = false;            // od nowa, nawet gdy emulator ma tę grę otwartą w tle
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

// Wersja stanu gry z wpisu `PCSX2 Savestate Version.id` w archiwum `.p2s`; pusta przy braku lub błędzie.
[[nodiscard]] std::optional<std::string> p2s_version(const std::filesystem::path& file);

// Czasy zmian plików `.p2s` (bez `.backup`) w `sstates` przed startem ArmSX2.
[[nodiscard]] std::map<std::string, std::int64_t> snapshot_p2s_stamps(
    const std::filesystem::path& sstates_dir);

// Podmienia kartę `Mcd001.ps2` i zgodne stany `.p2s` w folderze ArmSX2 na czas gry; przy pierwszym starcie
// kopiuje kartę z urządzenia, a poprzednią odkłada do `shared_root`.
[[nodiscard]] ClientResult<void> begin_armsx2_saves(const std::filesystem::path& shared_root,
                                                    const std::filesystem::path& ps2_dir,
                                                    const std::filesystem::path& saves_dir,
                                                    const std::string& chosen_state = {});

// Zabiera kartę z powrotem do folderu gry i przywraca odłożoną kartę urządzenia (bezpieczne przy ponowieniu).
[[nodiscard]] ClientResult<void> leave_armsx2_saves(const std::filesystem::path& shared_root);

// Kopiuje nowe lub zmienione stany `.p2s` (zgodne z wersją w `saves_states_dir`) z ArmSX2 po zakończeniu gry.
[[nodiscard]] ClientResult<void> collect_armsx2_states(
    const std::filesystem::path& ps2_dir, const std::filesystem::path& saves_states_dir,
    const std::map<std::string, std::int64_t>& before_stamps);

struct DeviceEmulators {
    // Pakiet zainstalowanego emulatora; pusty = nie ma go.
    std::function<std::string(const std::string& family)> find;
    // Otwiera grę i wraca, gdy gracz wróci do programu.
    std::function<std::expected<void, std::string>(const DeviceGame& game)> play;
};
// Ustawiane raz przy starcie programu; puste poza Androidem.
[[nodiscard]] DeviceEmulators& device_emulators();

}  // namespace es::cli::app
