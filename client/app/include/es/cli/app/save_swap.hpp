#pragma once
// Zapisy emulatorów, które trzymają wszystkie gry w jednym folderze (6c-4): na czas gry klient wstawia zapisy
// tej gry i gracza, a po grze zabiera to, co gra zmieniła. Dziennik pozwala dokończyć to po awarii.

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace es::cli::app {

[[nodiscard]] bool has_shared_saves(std::string_view family);

// Przed grą. Kończy najpierw przerwaną grę. Pliki innej gry albo innego gracza o tej samej nazwie trafiają do
// `<root>/data/zapisy-emulatorow`.
[[nodiscard]] std::expected<void, std::string> enter_saves(const std::filesystem::path& root,
                                                           std::string_view family,
                                                           const std::filesystem::path& emulator,
                                                           const std::filesystem::path& saves);
// Po grze, a po awarii przed następną. Bez dziennika nic nie robi.
[[nodiscard]] std::expected<void, std::string> leave_saves(const std::filesystem::path& root);

}  // namespace es::cli::app
