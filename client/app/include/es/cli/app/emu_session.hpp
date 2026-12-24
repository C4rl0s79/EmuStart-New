#pragma once
// Ustawienia emulatora tylko na czas gry (6b-12, ARCHITECTURE §6.7): zmienione klucze wracają po wyjściu, a
// po awarii klienta przy następnym starcie, z dziennika `<root>/data/sessions/emulator.json` (T-76).

#include "es/cli/app/emu_config.hpp"

#include <expected>
#include <filesystem>
#include <map>
#include <string>

namespace es::cli::app {

// Zapisuje dziennik, potem zmienia klucze plików (pod `root`). Niedokończona sesja jest najpierw cofana.
[[nodiscard]] std::expected<void, std::string> begin_emu_session(
    const std::filesystem::path& root, const std::map<std::filesystem::path, IniValues>& files);
// Przywraca klucze z dziennika; bez dziennika nic.
[[nodiscard]] std::expected<void, std::string> end_emu_session(const std::filesystem::path& root);

// RetroArch gra na kopii `retroarch.cfg` w `work_dir`. Wynik: ścieżka kopii dla `--config`.
[[nodiscard]] std::expected<std::filesystem::path, std::string> begin_retroarch_session(
    const std::filesystem::path& emu_dir, const std::filesystem::path& work_dir);
// Ustawienia zmienione przez gracza w menu RetroArcha wracają do `retroarch.cfg`, bez ustawień sesji
// (`append_cfg`).
[[nodiscard]] std::expected<void, std::string> end_retroarch_session(const std::filesystem::path& emu_dir,
                                                                     const std::filesystem::path& work_dir,
                                                                     const std::filesystem::path& append_cfg);

// Usuwa z `work_dir` ustawienia sesji: jest w nich token konta osiągnięć.
void discard_retroarch_session(const std::filesystem::path& work_dir);

// Straż szybkich zapisów RetroArcha: po wczytaniu stanu 4 następny zapis trafia na 5, także gdy 5 już
// istnieje. Kopia stanów sprzed gry leży w `state_dir/.przed-gra`; po grze nadpisany stan wraca na swój
// numer, a nowy dostaje wolny. `guard_states` najpierw kończy straż przerwaną awarią.
[[nodiscard]] std::expected<void, std::string> guard_states(const std::filesystem::path& state_dir);
[[nodiscard]] std::expected<void, std::string> release_states(const std::filesystem::path& state_dir);

// Wybrany stan `name` jako autozapis wczytywany przy starcie (jak EmustartNXT; `--entryslot` ustawiałby numer
// następnego zapisu). Autozapis gracza czeka w `state_dir/.autozapis`; po grze wraca, chyba że gra zapisała
// nowszy.
[[nodiscard]] std::expected<void, std::string> begin_chosen_state(const std::filesystem::path& state_dir,
                                                                  const std::string& name);
[[nodiscard]] std::expected<void, std::string> end_chosen_state(const std::filesystem::path& state_dir);

}  // namespace es::cli::app
