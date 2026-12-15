#pragma once

// Wpisy [Registry] instalatora Inno Setup `galaxy_*.exe` z depotów GOG (5c-35d), port EmustartNXT
// `goginno.py`. GOG Galaxy uruchamia ten instalator z UAC (pobiera i rejestruje klienta Galaxy, skróty,
// deinstalator, rejestr). Nie uruchamiamy go: z nagłówka `setup.0` (Inno 5.5.0 unicode, LZMA1 w kawałkach
// 4096 B z CRC32) czytamy tylko wpisy rejestru; finalizacja zapisuje je jak `setRegistry` (gog_script.hpp
// `galaxy_steps`).

#include "es/cli/app/gog_finalizer.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct InnoReg {
    std::string root;  // HKCR, HKCU, HKLM, HKU
    std::string subkey;
    std::string name;
    std::string data;  // UTF-8; typ `binary`: surowe bajty
    std::string type;  // "" (sam klucz), string, expandstring, dword, binary, multistring, qword
    std::string tasks;
    std::string languages;
    std::string check;
    friend bool operator==(const InnoReg&, const InnoReg&) = default;
};

// Limit rozpakowanego nagłówka (instalatory GOG: kilkaset KiB).
inline constexpr std::size_t kMaxInnoHeader = 64U * 1024U * 1024U;

// Rozpakowany nagłówek `setup.0`; inna wersja Inno, zły CRC albo za duży nagłówek → błąd.
[[nodiscard]] ClientResult<std::string> inno_header(const std::filesystem::path& exe);

// Wpisy rejestru z nagłówka (powtórzenia raz). Wpis = napis klucza zaczynający się od `Software\`.
[[nodiscard]] std::vector<InnoReg> inno_registry(std::string_view header);

// Wpisy do odtworzenia, jak NXT `game_registry` (definicja w gog_script.cpp): bez wpisów GOG.com i
// deinstalatora, bez zadań (`Tasks`), bez warunków `Check` innych niż `Is32bit`/`Is64bit` (Windows 64-bit),
// tylko dla języka instalacji (`language` jak w skrypcie, np. `pl`); `Layers` przez filtr flag zgodności (bez
// RUNASADMIN), reszta jak `setRegistry`. Wpis z nieznanym symbolem Inno → krok pominięty.
[[nodiscard]] std::vector<ScriptStep> galaxy_steps(const std::vector<InnoReg>& entries,
                                                   const ScriptFolders& f, const std::string& pid,
                                                   const std::string& language);

}  // namespace es::cli::app
