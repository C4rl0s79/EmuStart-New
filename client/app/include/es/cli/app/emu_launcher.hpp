#pragma once
// Przygotowanie uruchomienia gry emulowanej (Etap 6b-7, ADR 0004/0017/0018/0021).

#include "es/cli/app/achievements.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/cli/infra/process.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

struct EmuLaunchRequest {
    std::string game_id;
    std::int64_t variant_id = 0;
    std::filesystem::path emulator_exe;
    std::optional<std::filesystem::path> core_dll;  // dla RetroArch
    std::filesystem::path rom_path;
    std::vector<std::filesystem::path> multi_disc_paths;  // jeśli >1, generuje .m3u
    std::filesystem::path save_dir;
    std::filesystem::path state_dir;
    std::filesystem::path bios_dir;
    std::filesystem::path console_disk;  // xemu: dysk konsoli tego gracza
    std::filesystem::path config_dir;    // katalog na appendconfig / tymczasowe .m3u
    std::map<std::string, std::string> policy_overrides;
    bool menu = false;                      // sam emulator, bez gry (8-72)
    bool keyboard = false;                  // system komputerowy: klawiatura należy do gry
    bool full_version = false;              // Xenia: gra ze sklepu jako pełna wersja
    std::optional<RaAccount> achievements;  // brak = konto wpisane w emulatorze zostaje bez zmian
};

struct EmuLaunchSpec {
    std::filesystem::path executable;
    std::vector<std::string> args;
    std::filesystem::path working_dir;
    std::string family;
    std::string core_name;
    std::filesystem::path effective_rom;
    std::filesystem::path save_path;  // gdzie emulator naprawdę zapisuje grę
    // Klucze plików ini ustawiane tylko na czas gry (`begin_emu_session`). RetroArch: `append_cfg`.
    std::map<std::filesystem::path, IniValues> session;
    std::filesystem::path append_cfg;
    infra::EnvVars env;  // pad gracza dla emulatorów na SDL
};

// Nazwa listy płyt gry. RetroArch nazywa od niej zapisy, więc na każdym urządzeniu jest taka sama.
[[nodiscard]] std::string playlist_name(std::string_view game_id, std::int64_t variant_id);

// Przygotowuje tryb przenośny, politykę/przekierowanie zapisów (bez junctionów), opcjonalne .m3u
// oraz zwraca gotową specyfikację procesu do uruchomienia.
[[nodiscard]] std::expected<EmuLaunchSpec, std::string> prepare_emu_launch(const EmuLaunchRequest& req);

// Rejestruje lokalizację zapisów gry w tabeli `save_locations` bazy klienta.
[[nodiscard]] std::expected<void, std::string> record_emu_save_location(
    db::Database& client_db, const EmuLaunchRequest& req, const EmuLaunchSpec& spec,
    const std::optional<std::string>& serial = std::nullopt);

}  // namespace es::cli::app
