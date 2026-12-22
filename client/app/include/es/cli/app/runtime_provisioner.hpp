#pragma once

// Emulatory, rdzenie i BIOS-y na tym komputerze (ADR 0018): wszystkie z `GET /runtime/packages`, w kolejności
// serwera, oraz komplet pakietów jednej gry z ROM-u (`GET /games/{id}/runtime` → BIOS, emulator, rdzeń, ROM).

#include "es/api/dto.hpp"
#include "es/cli/app/package_installer.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Stały katalog pakietu względem <root> (ADR 0014); pusty = to nie jest emulator, rdzeń ani BIOS.
[[nodiscard]] std::string runtime_dir(std::string_view package_id);
// `roms/<system>/<skrót gry>/<wersja>`.
[[nodiscard]] std::string rom_dir(const api::RuntimeResolution& runtime);

// Zapisany zestaw gry (`runtime_bindings`).
struct RuntimeBinding {
    std::string rom;
    std::string emulator;
    std::optional<std::string> core;
};

class RuntimeProvisioner {
public:
    RuntimeProvisioner(Session& session, PackageInstaller& installer, db::Database& database) noexcept
        : session_(&session), installer_(&installer), db_(&database) {}

    // Pakiety środowisk z serwera, których tu nie ma, w kolejności instalacji.
    [[nodiscard]] ClientResult<std::vector<api::RuntimePackage>> missing();
    // Instaluje albo wznawia jeden pakiet środowiska; zainstalowany = nic.
    [[nodiscard]] ClientResult<void> install(const std::string& package_id, const InstallOptions& options);
    // Usuwa pakiety środowisk wycofane z serwera, których nie używa żadna gra. Wynik: ile usunięto.
    [[nodiscard]] ClientResult<std::size_t> prune(const std::vector<std::string>& gone);

    // Zestaw gry z serwera. Odmowa z powodem dla gracza (np. brak emulatora na serwerze): `protocol`.
    [[nodiscard]] ClientResult<api::RuntimeResolution> resolve(const std::string& game_id);
    // Brakujące pakiety zestawu, na końcu ROM (serwer może go najpierw przygotować), potem zapis zestawu.
    [[nodiscard]] ClientResult<void> install_game(const api::RuntimeResolution& runtime,
                                                  const InstallOptions& options);
    [[nodiscard]] ClientResult<std::optional<RuntimeBinding>> binding(const std::string& game_id);
    [[nodiscard]] ClientResult<void> forget(const std::string& game_id);

private:
    [[nodiscard]] ClientResult<void> fetch(const std::string& package_id, const std::string& rel_dir,
                                           const InstallOptions& options);
    // Czeka, aż serwer policzy sumy plików ROM-u (202 → 200).
    [[nodiscard]] ClientResult<void> wait_ready(const std::string& package_id, const InstallOptions& options);

    Session* session_;
    PackageInstaller* installer_;
    db::Database* db_;
};

}  // namespace es::cli::app
