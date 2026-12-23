#pragma once

// Gry GOG leżące na dysku bez wpisu w bazie klienta (6b-18), np. po poprzedniej wersji programu. Rozpoznanie
// po `goggame-<pid>.info`; o zgodności plików decyduje dopiero instalacja (manifest serwera), nigdy sam
// folder.

#include <filesystem>
#include <string>
#include <vector>

namespace es::cli::app {

struct FoundGame {
    std::string product_id;
    std::string dir;                     // jak `rel_dir` pakietu: względem <root> albo ścieżka bezwzględna
    std::string build_id;                // pusty = plik gry go nie podaje
    std::vector<std::string> languages;  // np. `en-US`
    std::vector<std::string> dlcs;       // product_id
};

// Bezpośrednie podfoldery `base` (jak w `PackageInstaller::base_dir`). Folder z kilkoma grami głównymi
// pominięty.
[[nodiscard]] std::vector<FoundGame> find_games(const std::filesystem::path& root, const std::string& base);

}  // namespace es::cli::app
