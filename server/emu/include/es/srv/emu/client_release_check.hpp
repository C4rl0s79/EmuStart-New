#pragma once

// `client_release_check` (8-2, 8-3, ADR 0015): nowe wydania z publicznego repozytorium programu. Klient
// trafia do `<dane>/clients`, skąd biorą go klienci i strona serwera, a serwer do `<dane>/server-release`,
// gdzie czeka na zgodę administratora. Działa tak samo na każdym serwerze.

#include "es/manifest/client_release.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::emu {

inline constexpr std::string_view kProgramRepo = "C4rl0s79/EmuStart-New";

// Wynik do logu albo błąd sieci/wydania. Podpis przed pobraniem ZIP-a, opis zapisany na końcu. `server` =
// wersja tego serwera: klient, który wymaga nowszego, nie jest pobierany.
[[nodiscard]] std::expected<std::string, std::string> check_client_release(
    const EmuNet& net, const std::filesystem::path& clients_dir, std::string_view server,
    std::string_view key = manifest::kReleaseKey);

// Nowsza wersja tego serwera (`server`) do `releases_dir`; niczego nie instaluje.
[[nodiscard]] std::expected<std::string, std::string> check_server_release(
    const EmuNet& net, const std::filesystem::path& releases_dir, std::string_view server,
    std::string_view key = manifest::kReleaseKey);

// Pobrana, podpisana i nowsza od `server` wersja serwera; nullopt = nie ma na co aktualizować.
[[nodiscard]] std::optional<manifest::ClientRelease> waiting_server_release(
    const std::filesystem::path& releases_dir, std::string_view server,
    std::string_view key = manifest::kReleaseKey);

// Sprawdza SHA-256 czekającej wersji i rozpakowuje ją do `fresh` (od nowa). Wynik: numer wersji.
[[nodiscard]] std::expected<std::string, std::string> unpack_server_release(
    const std::filesystem::path& releases_dir, const std::filesystem::path& fresh,
    const std::filesystem::path& extractor, std::string_view server,
    std::string_view key = manifest::kReleaseKey);

}  // namespace es::srv::emu
