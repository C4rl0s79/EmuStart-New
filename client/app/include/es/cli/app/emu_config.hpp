#pragma once
// Konfiguracja emulatorów, polityka, .m3u, tryb przenośny i deduplikacja ROM-ów (Etap 6b-7).
// Port reguł z EmuStartNXT (emulators.py, emupolicy.py).

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Rodzina emulatora z nazwy pliku exe ("retroarch", "duckstation", "pcsx2", "dolphin", ...).
[[nodiscard]] std::string emu_family(std::string_view exe_name);

// Czy emulator czyta archiwa ZIP natywnie (bez rozpakowywania).
[[nodiscard]] bool emu_zip_native(std::string_view exe_name);

// Czy emulator obsługuje playlisty wielopłytowe .m3u.
[[nodiscard]] bool emu_supports_m3u(std::string_view exe_name);

// Domyślny szablon argumentów (EMU_ARGS z EmuStartNXT). Placeholdery: %ROM%, %ROMDIR%, %SET%,
// %BIOSDIR%.
[[nodiscard]] std::string_view default_emu_args_template(std::string_view family);

// Rozwinięcie szablonu argumentów do listy argumentów procesu.
// Gdy szablon nie zawiera %ROM% ani %SET%, pełna ścieżka ROM trafia na koniec.
[[nodiscard]] std::vector<std::string> expand_emu_args(std::string_view args_template,
                                                       const std::filesystem::path& rom_path,
                                                       const std::filesystem::path& bios_dir);

// Domyślna polityka (RetroArch: klucze płaskie; pozostałe: "Sekcja|Klucz" = wartość),
// w tym wyłączenie auto-updaterów (T-25).
[[nodiscard]] std::map<std::string, std::string> default_emu_policy(std::string_view family);

// Tryb przenośny (ADR 0014: nic poza katalogiem klienta): pusty plik albo folder obok emulatora, którego
// szuka jego rodzina; pozostałe są przenośne same z siebie.
[[nodiscard]] std::expected<void, std::string> ensure_portable_mode(const std::filesystem::path& emu_dir,
                                                                    std::string_view family);

// Zapisuje plik `--appendconfig` dla RetroArch z przekierowaniem zapisów, stanów i BIOS-ów (bez junctionów).
[[nodiscard]] std::expected<void, std::string> write_retroarch_appendconfig(
    const std::filesystem::path& cfg_path, const std::filesystem::path& save_dir,
    const std::filesystem::path& state_dir, const std::filesystem::path& bios_dir,
    const std::map<std::string, std::string>& policy_overrides);

// Klucze pliku ustawień: `Sekcja|Klucz`, a bez `|` klucz przed pierwszą sekcją (retroarch.cfg). nullopt =
// brak klucza.
using IniValues = std::map<std::string, std::optional<std::string>>;
// Bieżące wartości podanych kluczy.
[[nodiscard]] std::expected<IniValues, std::string> read_ini_values(const std::filesystem::path& ini_path,
                                                                    const IniValues& keys);
// Ustawia albo usuwa podane klucze, reszta pliku bez zmian; podmiana całego pliku na końcu.
[[nodiscard]] std::expected<void, std::string> write_ini_values(const std::filesystem::path& ini_path,
                                                                const IniValues& values);
// Wszystkie klucze jednej sekcji; powtórzony klucz: pierwsza wartość.
[[nodiscard]] std::map<std::string, std::string> read_ini_section(const std::filesystem::path& path,
                                                                  std::string_view section);
// Wszystkie klucze pliku bez sekcji.
[[nodiscard]] std::map<std::string, std::string> read_flat_config(const std::filesystem::path& path);

// Osobna karta pamięci dla każdej gry zamiast wspólnej w folderze BIOS-ów (rdzenie Flycast i LRPS2); tylko
// gdy gracz nie ustawił tej opcji sam.
[[nodiscard]] std::expected<void, std::string> ensure_core_defaults(const std::filesystem::path& emu_dir,
                                                                    std::string_view core_name);

// Aktualizuje klucze `Sekcja|Klucz` w pliku INI emulatora (DuckStation, PCSX2, Dolphin) bez utraty reszty.
[[nodiscard]] std::expected<void, std::string> apply_ini_overrides(
    const std::filesystem::path& ini_path, const std::map<std::string, std::string>& section_key_values);

// Zapisuje playlistę `.m3u` z relatywnymi ścieżkami dysków (kolejność zachowana).
[[nodiscard]] std::expected<void, std::string> write_m3u_playlist(
    const std::filesystem::path& m3u_path, const std::vector<std::filesystem::path>& disc_paths);

// Deduplikacja ROM-u na NTFS: tworzy hardlink `dst` -> `src`, a w razie błędu (inny wolumen) kopiuje.
[[nodiscard]] std::expected<bool, std::string> link_or_copy_rom(const std::filesystem::path& src,
                                                                const std::filesystem::path& dst);

// Jedna kopia pliku tylko do odczytu pod dwiema nazwami (8-62): `dst` staje się dowiązaniem do `src`, gdy go
// nie ma albo ma tę samą treść. Inna treść zostaje; dysk bez dowiązań dostaje brakujący plik jako kopię.
void share_file(const std::filesystem::path& src, const std::filesystem::path& dst);

}  // namespace es::cli::app
