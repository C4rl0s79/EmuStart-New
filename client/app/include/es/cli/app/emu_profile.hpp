#pragma once
// Ustawienia emulatorów osobno dla gracza (6d-3): kopia gracza (`mine`) i pliki emulatora. Kopia nie ma
// wartości tego komputera (ścieżki, karta graficzna, dźwięk) ani haseł; przy wczytaniu zostają te z
// emulatora.

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

struct EmuProfile {
    std::string family;
    std::filesystem::path emulator;  // folder programu
    std::filesystem::path state;     // folder tego emulatora na stan po grze i podmienione pliki
};

[[nodiscard]] bool has_emu_profile(std::string_view family);

// Wiersze pliku ustawień, które wędrują z graczem. Pusto, gdy pliku nie da się bezpiecznie odczytać.
[[nodiscard]] std::string portable_settings(std::string_view family, std::string_view file,
                                            const std::string& text);

// Konto, które grało ostatnio, jeśli ustawienia zmieniły się od tamtej gry (zmiana w samym emulatorze).
[[nodiscard]] std::optional<std::string> changed_outside(const EmuProfile& emu);

// Gracz przywraca starszą wersję: jego niezapisane zmiany z emulatora jej nie nadpiszą.
void forget_changes(const std::filesystem::path& state, const std::string& account);

// Przed grą; `account` = kto zagra. Pusta kopia: emulator zostaje bez zmian.
[[nodiscard]] std::expected<void, std::string> load_emu_profile(const EmuProfile& emu,
                                                                const std::filesystem::path& mine,
                                                                const std::string& account);
// Po grze i po wyjściu emulatora; `account` = kto grał.
[[nodiscard]] std::expected<void, std::string> save_emu_profile(const EmuProfile& emu,
                                                                const std::filesystem::path& mine,
                                                                const std::string& account);

}  // namespace es::cli::app
