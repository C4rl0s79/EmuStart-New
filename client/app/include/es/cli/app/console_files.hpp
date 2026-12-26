#pragma once
// Pliki systemowe konsol dla emulatorów samodzielnych (8-34). Serwer dostarcza je w pakiecie
// `bios:<emulator>`, a klient wpisuje do emulatora albo instaluje przed pierwszą grą.

#include "es/cli/app/enrollment.hpp"
#include "es/cli/app/gog_exec.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace es::cli::app {

struct ConsoleSetup {
    std::string family;
    std::filesystem::path emulator_exe;
    std::filesystem::path files;      // folder pakietu z plikami
    std::filesystem::path disk;       // dysk konsoli tego gracza; tylko xemu
    std::filesystem::path extractor;  // es-extract; obok niego leży pusty dysk
};

// Obraz płyty dla xemu. Kopia całej płyty (Redump) ma przed grą część wideo, której xemu nie pomija, więc
// dostaje opis pliku z początkiem gry zamiast ścieżki.
[[nodiscard]] std::string xemu_disc(const std::filesystem::path& image);

// Nazwa folderu w `bios/` z plikami dla tej rodziny.
[[nodiscard]] std::string console_files_dir(std::string_view family);

// Wszystko, czego emulator potrzebuje, żeby ruszyć bez pytania gracza. Brak wymaganego pliku = zrozumiały
// błąd.
[[nodiscard]] ClientResult<void> prepare_console(const ConsoleSetup& setup, const RunIn& run,
                                                 const std::function<void(const std::string&)>& stage);

}  // namespace es::cli::app
