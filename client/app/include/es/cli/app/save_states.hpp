#pragma once

// Szybkie zapisy (stany) jednej gry w jednym slocie: lista i czynności gracza (6c-3). Działa na folderach;
// kto woła, pilnuje, żeby nie działał emulator.

#include "es/cli/app/enrollment.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct SavedState {
    std::string name;               // nazwa pliku; w koszu `<chwila usunięcia>/<nazwa>`
    std::optional<int> number;      // brak = autozapis albo stan przy wyjściu
    std::int64_t at = 0;            // UTC ms, czas pliku
    std::filesystem::path picture;  // plik dla `picture_bytes`; pusty = nie ma
};

// Nazwa do porównań, w których wielkość liter się nie liczy (jak na Windows).
[[nodiscard]] std::string folded_name(std::string_view name);
// Czas zapisu pliku, UTC ms; 0 = nie da się odczytać.
[[nodiscard]] std::int64_t file_time(const std::filesystem::path& file);

// `<gra>.state<N>` (bez numeru = 0), `<seria> (<crc>).<NN>.p2s` i `<seria>_<N>.sav`.
[[nodiscard]] std::optional<int> state_number(const std::string& name);
// Ta sama gra z innym numerem; `nullopt` = nazwa bez numeru albo numer spoza miejsc emulatora.
[[nodiscard]] std::optional<std::string> state_with_number(const std::string& name, int number);
// Wolna nazwa dla nowego stanu: RetroArch po najwyższym numerze, pozostałe pierwsza wolna. `used`: nazwy po
// `folded_name`.
[[nodiscard]] std::optional<std::string> free_state_name(const std::string& name,
                                                         const std::set<std::string>& used);

// Obrazek stanu dla es-imgdec: `<stan>.png` RetroArcha, zrzut w środku `.p2s` albo początek pliku
// DuckStation. Pusty = nie ma.
[[nodiscard]] std::string picture_bytes(const std::filesystem::path& picture);

// Od najnowszego.
[[nodiscard]] std::vector<SavedState> list_states(const std::filesystem::path& dir);
[[nodiscard]] std::vector<int> free_state_numbers(const std::filesystem::path& dir, const std::string& name);
[[nodiscard]] ClientResult<void> renumber_state(const std::filesystem::path& dir, const std::string& name,
                                                int number);
// Kopia (albo przeniesienie) na wolny numer w `to`; `to` może być tym samym folderem.
[[nodiscard]] ClientResult<void> copy_state(const std::filesystem::path& dir, const std::string& name,
                                            const std::filesystem::path& to, bool move);
// Przenosi stany `*.00.p2s` (z ArmSX2 sprzed A4-7) na pierwszy wolny slot `01..10` PCSX2.
void promote_zero_p2s_states(const std::filesystem::path& dir);

// „Zapisz i wyjdź” (8-69): stan Dolphina `<gra>.s<NN>`, który następne uruchomienie wczyta raz.
struct DolphinState {
    std::string name;
    std::int64_t at = 0;
    std::uintmax_t size = 0;
    bool operator==(const DolphinState&) const = default;
};
[[nodiscard]] std::optional<DolphinState> newest_dolphin_state(const std::filesystem::path& dir);
// `saves`: zapisy gry, więc znak idzie z nimi na inne komputery. Czyta tylko nazwę stanu, który tam jest.
[[nodiscard]] std::optional<std::string> resume_state(const std::filesystem::path& saves);
// Pusta nazwa usuwa znak.
[[nodiscard]] ClientResult<void> set_resume_state(const std::filesystem::path& saves,
                                                  const std::string& name);

// Kosz: `<kosz>/<chwila usunięcia>/<nazwa>`, 10 ostatnich.
[[nodiscard]] ClientResult<void> trash_state(const std::filesystem::path& dir, const std::string& name,
                                             const std::filesystem::path& trash);
[[nodiscard]] std::vector<SavedState> list_trash(const std::filesystem::path& trash);
[[nodiscard]] ClientResult<void> restore_state(const std::filesystem::path& trash, const std::string& name,
                                               const std::filesystem::path& dir);

}  // namespace es::cli::app
