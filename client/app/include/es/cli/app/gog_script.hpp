#pragma once

// Skrypt instalacyjny gry GOG (`goggame-<pid>.script`) jako lista sprawdzonych kroków (ADR 0010, ARCHITECTURE
// §6.1 krok 6). Bez dostępu do dysku i rejestru: tylko parsowanie z limitami, symbole, allowlista akcji,
// folderów i kluczy rejestru. Wykonuje `GogFinalizer`.

#include "es/cli/app/enrollment.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

enum class RegHive { hkcu, hklm };
enum class RegType { sz, expand_sz, dword, binary };

struct RegValue {
    RegHive hive = RegHive::hkcu;
    std::string subkey;  // `Software\…`, bez `Wow6432Node` (widok wybiera `wow64`)
    std::string name;    // puste = wartość domyślna klucza
    RegType type = RegType::sz;
    std::string data;    // `sz`/`expand_sz`: UTF-8; `dword`: liczba dziesiętnie; `binary`: surowe bajty
    bool wow64 = false;  // HKLM: widok 32-bitowy (`SOFTWARE\WOW6432Node\…`)
    friend bool operator==(const RegValue&, const RegValue&) = default;
};

// Foldery tego komputera dla symboli skryptu. Puste = brak (symbol nieznany).
// Katalog plików wsparcia GOG (flaga `support`) w katalogu gry.
inline constexpr std::string_view kSupportDir = "__support";

struct ScriptFolders {
    std::filesystem::path app;  // katalog gry
    std::filesystem::path documents;
    std::filesystem::path public_documents;
    std::filesystem::path app_data;
    std::filesystem::path local_app_data;
    std::filesystem::path program_data;
    std::filesystem::path saved_games;
    std::filesystem::path profile;
    std::string user_name;

    // `<app>/__support`: tam instalator klienta kładzie pliki z flagą `support`.
    [[nodiscard]] std::filesystem::path support() const { return app / kSupportDir; }
    // Poza katalogiem gry pliki wolno zapisywać tylko tu (decyzja użytkownika z 2026-12-12).
    [[nodiscard]] std::vector<std::filesystem::path> user_dirs() const {
        return {documents, app_data, local_app_data, saved_games};
    }
};

struct ScriptStep {
    enum class Kind {
        copy,          // `supportData` ze źródłem: plik albo folder (`folder`)
        make_folder,   // `supportData` bez źródła
        set_ini,       // `setIni`
        save_to_file,  // `saveToFile`
        registry,      // `setRegistry`
        save_path,     // `savePath`: folder zapisów (odinstalowanie go nie rusza)
        install_sdb,   // `installSDB`: baza zgodności Windows (`sdbinst`, UAC); `target` = plik, `value` =
                       // GUID
        execute,       // `Execute` (5c-35): `target` = program z katalogu gry, `source` = katalog roboczy,
                       // `value` = argumenty, `admin` = `runAsAdmin`
        read_only,     // `Execute` `{sys}/attrib.exe +r <plik>`: `target` = plik gry
        del_registry,  // `delRegistry` z nazwą wartości (5c-35d): `reg` = wartość do usunięcia (wraca przy
                       // odinstalowaniu)
        galaxy,        // `Execute galaxy_*.exe` (5c-35d): nie uruchamiany; finalizacja czyta wpisy rejestru z
                       // nagłówka Inno (`target`), gog_inno.hpp
        skipped,       // akcja spoza allowlisty albo warunek; tylko wpis w dzienniku
    };
    Kind kind = Kind::skipped;
    std::filesystem::path source;  // copy
    std::filesystem::path target;  // copy, make_folder, set_ini, save_to_file, save_path
    bool folder = false;           // copy: źródło jest folderem
    bool keep = false;             // nie nadpisuj istniejącego (`overwrite: false`, `saveGameData`)
    std::string section;           // set_ini
    std::string key;               // set_ini
    std::string value;             // set_ini; save_to_file: treść
    bool admin = false;            // execute: `runAsAdmin`
    RegValue reg;                  // registry
    std::string note;              // skipped: powód
    std::string once;              // `onlyOnce`: klucz akcji (SHA-256 jej JSON-a), pusty bez warunku
};

// Limity treści gry (THREAT-MODEL: pola `*.script` to dane z pakietu).
inline constexpr std::size_t kMaxScriptBytes = 1024 * 1024;
inline constexpr std::size_t kMaxScriptActions = 4096;
inline constexpr std::size_t kMaxRegText = 1024;  // nazwy i wartości rejestru (ADR 0010)

// Kroki skryptu w kolejności. `done_once`: klucze `onlyOnce` już wykonane w tej instalacji. Błąd = akcja,
// która musi się udać, ma złe dane (nieznany symbol, ścieżka poza dozwolonymi folderami, zły typ rejestru).
[[nodiscard]] ClientResult<std::vector<ScriptStep>> plan_script(std::string_view json,
                                                                const ScriptFolders& folders,
                                                                const std::string& product_id,
                                                                const std::string& language = {},
                                                                const std::set<std::string>& done_once = {});

// GUID bazy zgodności w postaci `{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}` małymi literami (skrypty GOG piszą
// też `{{…}` — nawias Inno Setup); nullopt = zły format.
[[nodiscard]] std::optional<std::string> sdb_guid(std::string_view text);

// Flagi zgodności Windows (5c-35) z `compatibilityFlags` zadań `goggame-*.info`, jak instalator GOG: wartość
// `AppCompatFlags\Layers` (nazwa = pełna ścieżka `.exe` gry, dane = flagi) w HKCU i HKLM. Tylko zadania
// `.exe` w katalogu gry i flagi z listy znanych warstw; `RUNASADMIN` pomijane (decyzja 2026-12-15: gra
// startuje bez UAC, klient śledzi jej proces). Pominięte flagi trafiają do `skipped`.
inline constexpr std::string_view kLayersKey =
    "Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
[[nodiscard]] std::vector<ScriptStep> compat_layer_steps(std::string_view info,
                                                         const std::filesystem::path& app);
// Wartość `Layers` z `compat_layer_steps` (także w poleceniu dla `es-elevate`): klucz `kLayersKey`, `REG_SZ`,
// nazwa = bezwzględna ścieżka `.exe`, dane = tylko flagi z listy.
[[nodiscard]] bool check_layer_value(const RegValue& v);

// Klucz `Software\…` dozwolony dla skryptu gry: bez drzew systemowych (Microsoft, Classes, Policies, …).
[[nodiscard]] bool allowed_subkey(std::string_view subkey);

// `p` leksykalnie w `root` (bez `..`, bez rozróżniania wielkości liter).
[[nodiscard]] bool path_inside(const std::filesystem::path& p, const std::filesystem::path& root);

// Treść pliku `.reg` (bez BOM; zapis w UTF-16LE robi wołający): ustawienie wartości albo ich usunięcie
// (`=-`). Wartości muszą przejść `check_reg_value`. `drop_keys` (`subkey`, `hive`, `wow64` = widok): klucze
// kasowane z podkluczami (`[-klucz]`) na końcu pliku.
[[nodiscard]] std::string reg_file(const std::vector<RegValue>& values, bool remove,
                                   const std::vector<RegValue>& drop_keys = {});

// Ograniczenia ADR 0010 dla wpisu z pliku `.reg`: długości, znaki sterujące, klucz z allowlisty.
[[nodiscard]] bool check_reg_value(const RegValue& v);

// Wartości `HKLM\SOFTWARE\GOG.com\Games\<pid>` zapisywane przez instalator GOG (szukają ich łatki i
// GOGDOSConfig).
struct GogInstallInfo {
    std::string product_id;
    std::string title;
    std::string language;  // kod (`en`, `pl`, `pt-br`); puste = angielski
    std::filesystem::path app;
    std::string exe;  // względem `app`; puste = brak zadania startowego
    std::string arguments;
    std::string working_dir;  // względem `app`; puste = `app`
    std::filesystem::path save_folder;
    std::string install_date;  // `RRRR-MM-DD GG:MM:SS`
};
[[nodiscard]] std::vector<RegValue> gog_install_values(const GogInstallInfo& info);

// Nazwa języka jak w instalatorze GOG (`english`, `polish`, `brazilian`, …).
[[nodiscard]] std::string gog_language_name(std::string_view code);

// Jeden klucz w treści pliku INI; pozostałe linie i końce linii bez zmian (jak `setIni` instalatora GOG).
[[nodiscard]] std::string ini_set(std::string_view content, std::string_view section, std::string_view key,
                                  std::string_view value);

}  // namespace es::cli::app
