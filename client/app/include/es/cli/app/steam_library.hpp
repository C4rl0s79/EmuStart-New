#pragma once

// Gry zainstalowane przez Steam (8-22): lista z plików Steama na tym komputerze i uruchamianie przez Steam.
// Tylko odczyt; instaluje, aktualizuje i usuwa sam Steam.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

// Folder Steama z rejestru; nullopt = nie ma Steama.
[[nodiscard]] std::optional<std::filesystem::path> steam_folder();

// Zainstalowane gry ze wszystkich bibliotek Steama, bez jego narzędzi, z kluczem `steam:<numer>`.
// nullopt = pliku nie da się teraz odczytać (Steam właśnie go zapisuje): zostaje poprzednia lista.
[[nodiscard]] std::optional<std::vector<api::LibraryItem>> steam_games(const std::filesystem::path& steam);

struct SteamHost {
    std::function<bool(std::uint32_t app)> open;  // `steam://rungameid/<app>`
    std::function<std::uint32_t()> running;       // numer uruchomionej gry, 0 = żadna
    std::function<void(std::chrono::milliseconds)> pause;
};
[[nodiscard]] SteamHost steam_host();

// Uruchamia grę i czeka na jej koniec. Steam może najpierw pytać albo aktualizować, stąd długi czas na start.
// Zwraca czas gry (zero = gracz przestał czekać, zanim ruszyła).
[[nodiscard]] ClientResult<std::chrono::milliseconds> play_steam(const std::string& game_id,
                                                                 const SteamHost& host,
                                                                 const std::function<bool()>& cancelled);

}  // namespace es::cli::app
