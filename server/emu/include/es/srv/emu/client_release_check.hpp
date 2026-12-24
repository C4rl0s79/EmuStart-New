#pragma once

// `client_release_check` (8-2, ADR 0015): nowe wydanie klienta z publicznego repozytorium programu do
// `<dane>/clients`, skąd biorą je klienci i strona serwera. Działa tak samo na każdym serwerze.

#include "es/manifest/client_release.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace es::srv::emu {

inline constexpr std::string_view kProgramRepo = "C4rl0s79/EmuStart-New";

// Wynik do logu albo błąd sieci/wydania. Podpis przed pobraniem ZIP-a, opis zapisany na końcu. `server` =
// wersja tego serwera: klient, który wymaga nowszego, nie jest pobierany.
[[nodiscard]] std::expected<std::string, std::string> check_client_release(
    const EmuNet& net, const std::filesystem::path& clients_dir, std::string_view server,
    std::string_view key = manifest::kReleaseKey);

}  // namespace es::srv::emu
