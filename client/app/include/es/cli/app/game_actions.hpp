#pragma once

// Akcje gry dla UI (ARCHITECTURE §6.1, §6.7): szczegóły z serwera, pakiet gry, stan instalacji, instalacja,
// uruchomienie zadania głównego z wysyłką sesji, deinstalacja. Bez Qt; wołane z wątku roboczego klienta.

#include "es/api/dto.hpp"
#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/launcher.hpp"
#include "es/cli/app/package_installer.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace es::cli::app {

enum class PackageState { none, installing, installed };

struct GameView {
    api::GameDetails details;
    std::string description;             // opis jako zwykły tekst (akapity rozdzielone pustą linią)
    std::optional<std::string> package;  // nullopt: brak pakietu do instalacji w tej wersji (Steam, emulacja)
    PackageState state = PackageState::none;
};

class GameActions {
public:
    GameActions(Session& session, PackageInstaller& installer, Launcher& launcher,
                GogFinalizer& finalizer) noexcept
        : session_(&session), installer_(&installer), launcher_(&launcher), finalizer_(&finalizer) {}

    [[nodiscard]] ClientResult<GameView> view(std::int64_t game_id);
    // Gra GOG: najpierw zależności (`gogr:*` do `redist/<id>`, tylko pliki), po plikach gry finalizacja
    // (ADR 0010). Odmowa UAC nie jest błędem: gra działa, wpisy HKLM czekają na ponowienie.
    [[nodiscard]] ClientResult<void> install(const GameView& game, const InstallOptions& options = {});
    // Zadanie główne; czeka na koniec gry, potem wysyła sesje (błąd wysyłki nie psuje wyniku gry).
    [[nodiscard]] ClientResult<PlayResult> play(const GameView& game);
    // Gra GOG: cofa finalizację, usuwa pliki, potem zależności nieużywane już przez inne gry.
    [[nodiscard]] ClientResult<void> uninstall(const GameView& game);

private:
    Session* session_;
    PackageInstaller* installer_;
    Launcher* launcher_;
    GogFinalizer* finalizer_;
};

// Wybór jednostek bez pytania użytkownika: angielski, bez niego pierwszy język z indeksu; bez DLC.
// shortcut: stały język do czasu pytania o języki przy instalacji (5c-3).
[[nodiscard]] manifest::Selection default_selection(const manifest::EsIndex& index);

// Bloki opisu (`DescriptionBlock`) jako zwykły tekst; punkty list z „• ”.
[[nodiscard]] std::string plain_description(const api::GameDescription& description);

}  // namespace es::cli::app
