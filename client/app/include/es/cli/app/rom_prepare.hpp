#pragma once
// Plik gry dla emulatora (6b-11c, port `launcher.py` z EmustartNXT): rozpakowanie archiwów, wybór ROM-u,
// kolejność płyt.

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct RomSource {
    std::filesystem::path dir;       // katalog pakietu `rom`
    std::string entry;               // plik startowy względem `dir`
    std::vector<std::string> files;  // pliki pakietu względem `dir`
    std::vector<std::string> exts;   // rozszerzenia gier systemu, małymi literami, bez kropki
    bool arcade = false;             // zestaw z automatu: ZIP zostaje ZIP-em
    bool snes_msu1 = false;          // zawsze rozpakuj ZIP razem z muzyką, także dla RetroArch
    int disc_count = 1;
    std::string emulator;  // nazwa pliku emulatora
    std::filesystem::path work_dir;
    std::filesystem::path extractor;  // es-extract.exe
};

struct PreparedRom {
    std::filesystem::path rom;
    std::vector<std::filesystem::path> discs;  // > 1: playlista .m3u
};

// Program emulatora wśród plików pakietu: rodzina zgodna, bez aktualizatorów, instalatorów i kopii starych
// wersji; najpłytszy, potem o najkrótszej nazwie.
[[nodiscard]] std::optional<std::string> pick_emulator_exe(const std::vector<std::string>& files,
                                                           std::string_view family);
// Pliki płyt do playlisty w kolejności płyt: bez ścieżek dźwięku i danych (`.bin`, `.wav`) oraz `.img` obok
// `.ccd`.
[[nodiscard]] std::vector<std::string> disc_entries(const std::vector<std::string>& files);
// Pliki gry z archiwum: o rozszerzeniach systemu, a bez takich wszystko poza plikami towarzyszącymi (muzyka,
// opisy).
[[nodiscard]] std::vector<std::string> pick_roms(const std::vector<std::string>& files,
                                                 const std::vector<std::string>& exts);

[[nodiscard]] std::expected<PreparedRom, std::string> prepare_rom(const RomSource& source);

}  // namespace es::cli::app
