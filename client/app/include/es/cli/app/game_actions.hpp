#pragma once

// Akcje gry dla UI (ARCHITECTURE §6.1, §6.7): szczegóły z serwera, pakiet gry, stan instalacji, instalacja,
// uruchomienie zadania głównego z wysyłką sesji, deinstalacja. Bez Qt; wołane z wątku roboczego klienta.

#include "es/api/dto.hpp"
#include "es/cli/app/found_games.hpp"
#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/launcher.hpp"
#include "es/cli/app/package_installer.hpp"
#include "es/cli/app/runtime_provisioner.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

enum class PackageState { none, installing, installed };

// Plik extras do wyboru w UI: ścieżka z manifestu (`extras/<plik>`), rozmiar, czy wybrany (zainstalowany
// albo, przed instalacją, domyślnie tak).
struct ExtrasFile {
    std::string path;
    std::uint64_t size = 0;
    bool selected = true;
};

// DLC pakietu gry GOG do wyboru (5c-8): nazwa z indeksu, rozmiar plików dla Windows w domyślnym języku.
struct DlcView {
    std::string product_id;
    std::string title;
    std::uint64_t size = 0;
    bool selected = true;  // przed instalacją: wszystkie (decyzja użytkownika), potem z zapisu
};

// Koszt instalacji z planu pakietu (8-38). Przybliżony: bez bibliotek Windows i emulatora, jeśli ich brak.
struct InstallCost {
    std::uint64_t download = 0;
    std::uint64_t disk = 0;  // z zapasem, jak przy sprawdzaniu miejsca przez instalator
    DiskPlace place;
};

struct GameView {
    api::GameDetails details;
    std::string description;             // opis jako zwykły tekst (akapity rozdzielone pustą linią)
    std::optional<std::string> package;  // nullopt: brak pakietu do instalacji w tej wersji (Steam, emulacja)
    PackageState state = PackageState::none;
    // Języki pakietu do wyboru przed instalacją (domyślny pierwszy); puste: jeden język albo gra
    // zainstalowana.
    std::vector<std::string> languages;
    // Pliki języków nadpisują się nawzajem (`release.source.single_language`, 5c-16): tylko jeden język.
    bool single_language = false;
    // Extras pobrane przez serwer (`gogx:<pid>`); nullopt = brak. Na dysku w `<katalog>/extras`.
    std::optional<std::string> extras;
    std::uint64_t extras_bytes = 0;
    bool extras_installed = false;
    std::filesystem::path extras_dir;  // gdy zainstalowane
    // Pełna lista z serwera; pusta = serwer niedostępny (wtedy bez wyboru: wszystkie pliki).
    std::vector<ExtrasFile> extras_files;
    std::string server_build;   // wersja GOG na serwerze (niezainstalowana gra, 6b-18); pusta = nieznana
    std::vector<DlcView> dlcs;  // DLC w pakiecie (posortowane po nazwie); puste = gra bez DLC
    // Zadania startowe zainstalowanej gry (5c-42) i klucz wybranego wariantu.
    std::vector<LaunchTask> launch_tasks;
    std::string selected_task;
    bool newer = false;       // serwer ma nowszą wersję zainstalowanej gry (8-107)
    bool unfinished = false;  // instalacja czeka na zgodę w oknie UAC (8-35)
    // Gra z ROM-u: zestaw pakietów z serwera; bez niego `problem` mówi graczowi, dlaczego.
    std::optional<api::RuntimeResolution> runtime;
    std::string problem;
    std::optional<InstallCost> cost;                   // gra do pobrania, wybór domyślny
    std::vector<api::EmulatorOption> pending_options;  // wybór także podczas pobierania rdzenia
};

class GameActions {
public:
    GameActions(Session& session, PackageInstaller& installer, Launcher& launcher, GogFinalizer& finalizer,
                RuntimeProvisioner& provisioner) noexcept
        : session_(&session),
          installer_(&installer),
          launcher_(&launcher),
          finalizer_(&finalizer),
          provisioner_(&provisioner) {}

    // Języki gracza od najważniejszego (7-15): domyślny język instalacji.
    void set_languages(std::vector<std::string> languages) { languages_ = std::move(languages); }
    [[nodiscard]] ClientResult<GameView> view(const std::string& game_id);
    // Koszt gry GOG przy wyborze z okna instalacji; `extras_bytes` = rozmiar zaznaczonych extras.
    [[nodiscard]] ClientResult<InstallCost> cost(const std::string& package,
                                                 const std::vector<std::string>& languages,
                                                 const std::optional<std::vector<std::string>>& dlcs,
                                                 std::uint64_t extras_bytes);
    // Gra GOG: najpierw zależności (`gogr:*` do `redist/<id>`, tylko pliki), po plikach gry finalizacja
    // (ADR 0010). Odmowa UAC nie jest błędem: gra działa, wpisy HKLM czekają na ponowienie.
    // `languages`: wybór gracza spośród `GameView::languages` (pierwszy = główny); pusty = domyślny.
    // `with_extras`: po grze także extras; extras pobrane wcześniej (gra niezainstalowana) trafiają do
    // katalogu gry.
    // `dlcs`: wybrane DLC (product_id); nullopt = wszystkie.
    [[nodiscard]] ClientResult<void> install(
        const GameView& game, const InstallOptions& options = {},
        const std::vector<std::string>& languages = {}, bool with_extras = false,
        const std::vector<std::string>& extras_skipped = {},
        const std::optional<std::vector<std::string>>& dlcs = std::nullopt, const std::string& dir = {});
    // Gra obecna na dysku bez wpisu (6b-18): instalacja w jej folderze z językiem i DLC z plików gry; zgodne
    // pliki zostają, reszta jest pobierana.
    [[nodiscard]] ClientResult<void> adopt(const GameView& game, const FoundGame& found,
                                           const InstallOptions& options = {});
    // Nowy wybór DLC zainstalowanej gry: pliki nowych DLC dociągnięte, odznaczonych usunięte z dysku.
    [[nodiscard]] ClientResult<void> choose_dlcs(const GameView& game, const std::vector<std::string>& dlcs,
                                                 const InstallOptions& options = {});
    // Extras do katalogu gry, a gdy gra niezainstalowana do `extras/<install_dir>`; `skipped` = ścieżki
    // pominięte przez gracza.
    [[nodiscard]] ClientResult<void> install_extras(const GameView& game, const InstallOptions& options = {},
                                                    const std::vector<std::string>& skipped = {});
    // Nowy wybór zainstalowanych extras: brakujące pliki dociągnięte, pominięte usunięte z dysku.
    [[nodiscard]] ClientResult<void> choose_extras(const GameView& game,
                                                   const std::vector<std::string>& skipped,
                                                   const InstallOptions& options = {});
    // Usuwa extras z dysku (z grą albo bez niej).
    [[nodiscard]] ClientResult<void> remove_extras(const GameView& game);
    // Okno odinstalowania: `extras_remove` = ścieżki plików extras do usunięcia (reszta zostaje), potem gra,
    // gdy `remove_game`; extras zostawione przy usuwanej grze wracają do `extras/<install_dir>`.
    [[nodiscard]] ClientResult<void> remove(const GameView& game, bool remove_game,
                                            const std::vector<std::string>& extras_remove,
                                            const InstallOptions& options = {});
    // NAPRAW (gra GOG zainstalowana): biblioteki i wpisy HKLM czekające na zgodę UAC, potem sprawdzenie
    // plików; wynik dla gracza przez `options.notice`. Uszkodzonych plików nie pobiera ponownie.
    [[nodiscard]] ClientResult<void> repair(const GameView& game, const InstallOptions& options = {});
    // Nowsza wersja zainstalowanej gry GOG; pliki `keep` i wybór gracza zostają.
    [[nodiscard]] ClientResult<void> update(const GameView& game, const InstallOptions& options = {});
    // Zapisuje wybrany wariant zadania startowego per gra w bazie klienta (5c-42).
    // Wersja gry z ROM-u wybrana na koncie; nullopt = domyślna serwera.
    [[nodiscard]] ClientResult<void> choose_variant(const std::string& game_id,
                                                    std::optional<std::int64_t> variant) {
        return provisioner_->choose_variant(game_id, variant);
    }
    // Emulator tylko dla tej gry (platforma: `RuntimeProvisioner`, 8-31); `key` z `emulator_key`, pusty =
    // wybór serwera.
    [[nodiscard]] ClientResult<void> choose_emulator(const GameView& game, const std::string& key);
    [[nodiscard]] static std::string emulator_key(const api::EmulatorChoice& choice);
    [[nodiscard]] ClientResult<void> choose_task(const GameView& game, const std::string& key);
    // Zadanie główne (lub wybrany wariant z bazy); czeka na koniec gry, potem wysyła sesje. Gra z ROM-u:
    // najpierw brakujące BIOS-y, emulator i rdzeń.
    [[nodiscard]] ClientResult<PlayResult> play(const GameView& game, const InstallOptions& options = {},
                                                SaveChoice saves = SaveChoice::ask,
                                                const std::string& state = {});
    // Gra GOG: cofa finalizację, usuwa pliki, potem zależności nieużywane już przez inne gry.
    // `keep_extras`: extras zostają na dysku w `extras/<install_dir>`, inaczej są usuwane razem z grą.
    [[nodiscard]] ClientResult<void> uninstall(const GameView& game, bool keep_extras = false);

    // Dla `PackageInstaller::set_before_update` i `set_after_update`: biblioteki nowej wersji i ustawienia
    // gry.
    [[nodiscard]] ClientResult<void> before_update(const std::string& package_id,
                                                   const InstallOptions& options);
    void after_update(const std::string& package_id);

    // Sesja podniesienia (5c-23): wołana na początku instalacji i naprawy gry GOG (jedno okno UAC); sesja
    // trwa, dopóki żyje zwrócony obiekt.
    void set_elevation(std::function<std::shared_ptr<void>()> open) { elevation_ = std::move(open); }

private:
    [[nodiscard]] InstallCost cost_of(const manifest::EsIndex& index, const manifest::Selection& selection,
                                      std::uint64_t extras_bytes);
    [[nodiscard]] ClientResult<void> place_extras(const GameView& game);
    [[nodiscard]] ClientResult<GogInstallInfo> gog_info(const std::string& package_id,
                                                        const std::string& title);
    [[nodiscard]] ClientResult<void> fetch_requires(const std::vector<std::string>& deps,
                                                    const InstallOptions& options);
    // Czekające biblioteki i kroki za zgodą Windows.
    [[nodiscard]] ClientResult<void> prepare(const std::string& package_id, const std::string& title,
                                             const InstallOptions& options);
    [[nodiscard]] ClientResult<void> run_redists(const std::vector<std::string>& deps,
                                                 const InstallOptions& options);

    Session* session_;
    PackageInstaller* installer_;
    Launcher* launcher_;
    GogFinalizer* finalizer_;
    RuntimeProvisioner* provisioner_;
    std::function<std::shared_ptr<void>()> elevation_;
    std::vector<std::string> languages_;
};

// Wybór domyślny: najważniejszy język gracza (`player`), bez trafienia angielski, bez niego pierwszy z
// indeksu; wszystkie DLC (decyzja użytkownika 2026-12-14).
[[nodiscard]] manifest::Selection default_selection(const manifest::EsIndex& index,
                                                    const std::vector<std::string>& player = {});
// Wybór gracza: tylko języki z indeksu, w jego kolejności (pierwszy = główny); bez trafień = domyślny.
// `dlcs`: tylko DLC z indeksu; nullopt = wszystkie.
[[nodiscard]] manifest::Selection chosen_selection(
    const manifest::EsIndex& index, const std::vector<std::string>& languages,
    const std::optional<std::vector<std::string>>& dlcs = std::nullopt);
// DLC indeksu (product_id jednostek innych niż gra) z nazwami z `release.source.dlc_names`, po nazwie.
[[nodiscard]] std::vector<DlcView> index_dlcs(const manifest::EsIndex& index);
// Języki indeksu do pokazania graczowi: domyślny pierwszy, reszta alfabetycznie.
[[nodiscard]] std::vector<std::string> index_languages(const manifest::EsIndex& index,
                                                       const std::vector<std::string>& player = {});
// `release.source.single_language` (5c-16): języki gry się wykluczają.
[[nodiscard]] bool single_language(const manifest::EsIndex& index);

// Bloki opisu (`DescriptionBlock`) jako zwykły tekst; punkty list z „• ”.
[[nodiscard]] std::string plain_description(const api::GameDescription& description);

}  // namespace es::cli::app
