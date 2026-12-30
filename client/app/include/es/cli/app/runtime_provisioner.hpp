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
#ifdef _WIN32
inline constexpr bool kWindows = true;
#else
inline constexpr bool kWindows = false;
#endif
// Emulatory i rdzenie na serwerze to programy dla Windows; BIOS-y i gry są wspólne dla wszystkich systemów.
[[nodiscard]] bool runs_here(std::string_view package_id, bool windows = kWindows);
// `<base>/<system>/<skrót gry>/<wersja>`; `base` = folder ROM-ów (`roms` albo z ustawień).
[[nodiscard]] std::string rom_dir(const std::string& base, const api::RuntimeResolution& runtime);

// Zapisany zestaw gry (`runtime_bindings`).
struct RuntimeBinding {
    std::int64_t variant_id = 0;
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
    // Zainstalowana wersja gry zostaje, gdy zmieniła się tylko wersja domyślna serwera (nowa rewizja w
    // kolekcji).
    [[nodiscard]] ClientResult<api::RuntimeResolution> resolve(const std::string& game_id);
    // Wersja gry wybrana na koncie; nullopt = domyślna serwera.
    [[nodiscard]] ClientResult<void> choose_variant(const std::string& game_id,
                                                    std::optional<std::int64_t> variant);
    // Emulator wybrany na koncie dla gry albo całego systemu; nullopt = wybór serwera.
    [[nodiscard]] ClientResult<void> choose_game_emulator(const std::string& game_id,
                                                          const std::optional<api::EmulatorChoice>& choice);
    [[nodiscard]] ClientResult<api::SystemEmulatorList> system_emulators();
    [[nodiscard]] ClientResult<void> choose_system_emulator(const std::string& system_id,
                                                            const std::optional<api::EmulatorChoice>& choice);
    // Brakujące pakiety zestawu, na końcu ROM (serwer może go najpierw przygotować), potem zapis zestawu.
    [[nodiscard]] ClientResult<void> install_game(const api::RuntimeResolution& runtime,
                                                  const InstallOptions& options);
    // Błąd, gdy numer pakietu zajmuje gra pobrana z innego serwera.
    [[nodiscard]] ClientResult<void> check_origin(const std::string& package);
    // Po odtworzeniu dziennika pakietów dokończ wyłącznie zatwierdzone instalacje z tego serwera.
    [[nodiscard]] ClientResult<void> recover_bindings();
    [[nodiscard]] ClientResult<std::optional<RuntimeBinding>> binding(const std::string& game_id);
    // Usuwa wszystkie zainstalowane wersje ROM-u gry i jej zestaw; `rom_pkg` = pakiet bieżącej wersji.
    [[nodiscard]] ClientResult<void> uninstall_game(const std::string& game_id, const std::string& rom_pkg);

private:
    [[nodiscard]] ClientResult<void> remember_intent(const api::RuntimeResolution& runtime,
                                                     const std::string& dir);
    // Zainstalowana z tego serwera, w swoim folderze i z kompletem plików.
    [[nodiscard]] bool whole_install(const api::RuntimeResolution& runtime);
    [[nodiscard]] ClientResult<void> put_choice(const std::string& path, std::string body, const char* what);
    [[nodiscard]] ClientResult<api::RuntimeResolution> ask_runtime(const std::string& game_id,
                                                                   std::optional<std::int64_t> variant);
    [[nodiscard]] ClientResult<void> fetch(const std::string& package_id, const std::string& rel_dir,
                                           const InstallOptions& options);

    Session* session_;
    PackageInstaller* installer_;
    db::Database* db_;
};

}  // namespace es::cli::app
