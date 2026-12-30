#pragma once

// Foldery wspólne z emulatorami na telefonie i tablecie (A2-3): gdzie leżą i co EmuStart do nich dopisuje.

#include "es/cli/app/enrollment.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace es::cli::app {

inline constexpr const char* kRetroArchDirKey = "dir.retroarch";
inline constexpr const char* kPs2DirKey = "dir.ps2";
inline constexpr const char* kFoldersAskedKey = "dir.confirmed";  // gracz zatwierdził foldery

struct FolderList {
    std::string path;                  // pusta = wybór pamięci
    std::string parent;                // pusta = powrót do wyboru pamięci
    std::vector<std::string> folders;  // pełne ścieżki
};

// Podfoldery `path`; ścieżka spoza `roots` = lista pamięci. Folderu `Android` system nie udostępnia.
[[nodiscard]] FolderList list_folders(const std::vector<std::filesystem::path>& roots,
                                      const std::filesystem::path& path);
// Folder danych ArmSX2: ma w środku `memcards` i nazwę emulatora w ścieżce; pusty = nie znaleziono.
[[nodiscard]] std::filesystem::path find_ps2_dir(const std::filesystem::path& storage,
                                                 const std::filesystem::path& skip = {});
// Kopiuje z `from` do `to` tylko pliki, których tam nie ma. Wynik: ile dopisano.
[[nodiscard]] ClientResult<std::size_t> add_missing_files(const std::filesystem::path& from,
                                                          const std::filesystem::path& to,
                                                          const std::function<bool()>& stop);

}  // namespace es::cli::app
