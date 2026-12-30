#pragma once

// Uruchamianie gry natywnej (ARCHITECTURE §6.7, T-71): zadania z `goggame-<pid>.info`, `exe` tylko z
// manifestu instalacji, w katalogu pakietu, z rozszerzeniem `.exe` i bez punktów ponownej analizy na ścieżce
// w chwili startu. Czas gry zapisywany lokalnie i wysyłany `POST /me/sessions`.

#include "es/cli/app/achievements.hpp"
#include "es/cli/app/emu_input.hpp"
#include "es/cli/app/emu_profile.hpp"
#include "es/cli/app/gog_saves.hpp"
#include "es/cli/app/package_installer.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/cli/infra/client_db.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct LaunchTask {
    std::string name;
    std::string path;         // względem katalogu pakietu
    std::string arguments;    // dzielone jak przez `CommandLineToArgvW`, bez powłoki
    std::string working_dir;  // względem katalogu pakietu; puste = katalog `exe`
    bool primary = false;

    friend bool operator==(const LaunchTask&, const LaunchTask&) = default;
};

struct PlayResult {
    std::int64_t session_id = 0;
    std::int64_t started_at = 0;
    std::int64_t ended_at = 0;
    std::optional<SaveConflict> save_conflict;
};

// Zapisy jednej gry na ekranie „Zapisy” (6c-3).
struct SavesView {
    struct Slot {
        std::size_t states = 0;
        std::int64_t at = 0;  // UTC ms, najnowszy plik slotu; 0 = pusty
    };
    SaveGame game;  // `slot` = wybrany
    std::filesystem::path dir;
    std::array<Slot, api::kSaveSlots> places;  // `slots` to makro Qt
    std::vector<SavedState> states;            // wybranego slotu
    std::vector<SavedState> trash;
    std::vector<SaveSync::Version> versions;  // puste także bez połączenia
};
struct SavesChange {
    enum class What { slot, number, copy, move, remove, restore, version };
    What what = What::slot;
    std::string name;                           // stan
    int number = 0;                             // slot albo nowy numer stanu
    std::int64_t version = 0;                   // wersja z serwera
    api::SaveKind kind = api::SaveKind::saves;  // wersji
};

// Zadania `FileTask` z plikiem `.exe`, `.bat`, `.cmd` albo `.lnk` (5c-35d) z treści `goggame-*.info`, jak GOG
// Galaxy i EmustartNXT
// (`pick_play_task`): pierwsze = zadanie do GRAJ (widoczne zadanie gry, potem główne; ukryte zadanie gry
// tylko jako jedyny plik gry obok widocznego launchera), dalej pozostałe widoczne. Zła treść = pusta lista.
[[nodiscard]] std::vector<LaunchTask> play_tasks_of(std::string_view info);

// Jak EmuStart i NXT `_args_in_root`: zadanie bez `workingDir`, a plik z argumentów (DOSBox: `-conf x.conf`)
// leży w katalogu gry `dir`, nie obok programu (`exe_dir`) → gra startuje z katalogu gry.
[[nodiscard]] bool args_in_root(const std::string& arguments, const std::filesystem::path& dir,
                                const std::filesystem::path& exe_dir);

struct InnoReg;
// Zadanie `.lnk` (skrót tworzy instalator `galaxy_*.exe`, którego nie uruchamiamy) → program z wpisów
// `GOG.com\Games\<pid>` tego instalatora (`EXE`, `LAUNCHPARAM`, `WORKINGDIR`), jak NXT `_lnk_target`.
[[nodiscard]] std::optional<LaunchTask> lnk_task(const LaunchTask& task, const std::vector<InnoReg>& entries,
                                                 const std::string& pid);

class Launcher {
public:
    Launcher(Session& session, PackageInstaller& installer, db::Database& database) noexcept
        : session_(&session),
          installer_(&installer),
          db_(&database),
          log_(database),
          saves_(session, database) {}

    // `play_tasks_of` każdego pliku `goggame-*.info` z manifestu w katalogu głównym pakietu.
    [[nodiscard]] ClientResult<std::vector<LaunchTask>> tasks(const std::string& package_id);
    // Stabilny klucz wariantu zadania startowego (5c-42) i wybór zapamiętany per gra w bazie klienta.
    [[nodiscard]] static std::string task_key(const LaunchTask& task);
    [[nodiscard]] std::optional<std::string> selected_task(const std::string& game_id);
    [[nodiscard]] ClientResult<void> select_task(const std::string& game_id, const std::string& key);
    // Uruchamia i czeka na koniec całego drzewa procesów; sesja zapisana lokalnie. Blokuje (wątek roboczy
    // UI).
    // Zapisy gry GOG (6c-5) są wymieniane jak w `play_rom`.
    [[nodiscard]] ClientResult<PlayResult> play(const std::string& package_id, const std::string& game_id,
                                                const LaunchTask& task,
                                                const std::function<void(const std::string&)>& stage = {},
                                                const std::function<void(const std::string&)>& notice = {},
                                                SaveChoice saves = SaveChoice::ask);
    // Treść `gog_saves.json`; bez niej zapisy gier GOG zostają na komputerze.
    void set_gog_saves(std::function<std::string()> catalog) { gog_catalog_ = std::move(catalog); }
    // Co się dzieje z zapisami zainstalowanej gry GOG; `nullopt` = nie dotyczy albo nie da się sprawdzić.
    struct GogSavesPlace {
        bool synced = false;    // program zna miejsce i wymienia zapisy z serwerem
        bool registry = false;  // gra trzyma je w rejestrze Windows
        bool own = false;       // folder wskazany przez gracza
    };
    [[nodiscard]] std::optional<GogSavesPlace> gog_saves_place(const std::string& package_id);
    // Przed odinstalowaniem i aktualizacją: zapisy z folderu gry do paczki gracza, a gdy się nie da, do
    // kopii.
    [[nodiscard]] ClientResult<void> keep_gog_saves(const std::string& package_id);
    // Gra z ROM-u: pakiety zestawu muszą być zainstalowane. Przygotowuje plik gry i ustawienia emulatora
    // (zapisy w
    // `<root>/saves`), uruchamia go i czeka na koniec jak `play`. Zapisy są wymieniane z serwerem przed grą
    // i po niej (6c-2); `save_conflict` w wyniku = gra nie ruszyła, gracz ma wybrać wersję.
    // Zapisy na ekranie są z innego slotu niż wybrany teraz (zmieniło go inne urządzenie).
    [[nodiscard]] bool other_slot_shown(const SaveGame& game) const {
        return shown_ && shown_->key == game.key && shown_->slot != game.slot;
    }
    [[nodiscard]] ClientResult<PlayResult> play_rom(
        const api::RuntimeResolution& runtime, const std::function<void(const std::string&)>& stage = {},
        const std::function<void(const std::string&)>& notice = {}, SaveChoice saves = SaveChoice::ask,
        const std::string& state = {});
    // Emulator bez gry (8-72): gracz zmienia jego ustawienia, a po zamknięciu trafiają do jego kopii jak po
    // grze.
    [[nodiscard]] ClientResult<void> open_emulator(
        const std::string& package_id, const std::function<void(const std::string&)>& stage = {},
        const std::function<void(const std::string&)>& notice = {});
    // Ekran „Zapisy”. Zmiana jest odrzucana, gdy działa emulator.
    // Zadanie ma osobny `Launcher` (8-33), a ekran zapisów pokazał ten drugi.
    void follow_shown(std::optional<SaveGame> shown) { shown_ = std::move(shown); }
    [[nodiscard]] ClientResult<SavesView> saves_of(const api::RuntimeResolution& runtime);
    [[nodiscard]] ClientResult<void> change_saves(const api::RuntimeResolution& runtime,
                                                  const SavesChange& change,
                                                  const std::function<void(const std::string&)>& stage = {});
    // Zapisy zmienione bez połączenia albo przed tą wersją programu; wynik: liczba gier.
    // Nowsze zapisy z innych urządzeń gracza; w trakcie gry nic nie robi.
    [[nodiscard]] ClientResult<int> pull_saves(const std::function<bool()>& stop);
    [[nodiscard]] ClientResult<SaveCatchUp> upload_saves(
        const std::function<void(const std::string&)>& stage = {});
    // Poprzednie wersje ustawień emulatorów gracza (6d-3), dla emulatorów, w których już grał.
    struct EmuSettings {
        std::string family;
        std::vector<SaveSync::Version> versions;
    };
    [[nodiscard]] ClientResult<std::vector<EmuSettings>> emu_settings();
    [[nodiscard]] ClientResult<void> restore_emu_settings(const std::string& family, std::int64_t version);
    // Ostatnie dane gry z serwera (odpowiedź `GET /games/{id}` i zestaw uruchomienia gry z ROM-u), na grę bez
    // połączenia.
    struct RememberedGame {
        std::string details;
        std::optional<api::RuntimeResolution> runtime;
    };
    [[nodiscard]] ClientResult<void> remember(const std::string& game_id, const RememberedGame& game);
    [[nodiscard]] std::optional<RememberedGame> remembered(const std::string& game_id);
    // Folder gracza w `saves/` (ADR 0022), zapamiętany na grę bez połączenia. Pusty = jeszcze nieznany.
    [[nodiscard]] ClientResult<std::string> save_account(
        const std::function<void(const std::string&)>& stage = {});
    // Po awarii w trakcie gry: przywraca ustawienia emulatora zmienione na jej czas.
    void recover();
    // Program rozpakowujący archiwa; domyślnie `es-extract.exe` obok klienta.
    // Menu EmuStart w grze, której emulator nie ma własnego (6b-21).
    void set_game_menu(GameMenu menu) { menu_ = std::move(menu); }
    // Program się zamyka: przygotowana gra już nie startuje.
    void set_stopping(std::function<bool()> stopping) { stopping_ = std::move(stopping); }
    // Konto RetroAchievements gracza na tę grę (7-16); brak = bez zmian w emulatorze.
    void set_achievements(std::function<std::optional<RaAccount>()> get) { achievements_ = std::move(get); }
    // Wysyła niewysłane sesje paczkami po 100; wynik: liczba przyjętych.
    [[nodiscard]] ClientResult<std::size_t> upload_sessions();

private:
    struct GogGame {
        manifest::EsManifest files;
        GogSaves saves;  // `files` wskazuje na pole wyżej
        bool registry = false;
    };
    struct EmulatorProgram {
        std::filesystem::path dir;
        std::filesystem::path exe;
    };
    // Program z zainstalowanego pakietu; błąd także, gdy emulator z poprzedniej gry jeszcze działa.
    [[nodiscard]] ClientResult<EmulatorProgram> emulator_program(const std::string& package_id,
                                                                 const std::string& family);
    [[nodiscard]] std::filesystem::path extractor() const;
    [[nodiscard]] EmuProfile profile_of(const std::string& family,
                                        const std::filesystem::path& emulator_dir) const;
    [[nodiscard]] ClientResult<std::unique_ptr<GogGame>> gog_game(const std::string& package_id);
    // Ustawienia gracza do emulatora (przed grą) i z powrotem (po grze).
    [[nodiscard]] ClientResult<void> load_settings(const EmuProfile& emu, const std::string& account);
    [[nodiscard]] ClientResult<void> keep_settings(const EmuProfile& emu, const std::string& account);
    // Konto, emulator, rdzeń i wybrany slot gry; rdzeń musi być zainstalowany.
    [[nodiscard]] ClientResult<SaveGame> save_game(const api::RuntimeResolution& runtime);
    // Android: gra w emulatorze zainstalowanym w systemie.
    [[nodiscard]] ClientResult<PlayResult> play_on_device(
        const api::RuntimeResolution& runtime, const std::function<void(const std::string&)>& stage,
        const std::function<void(const std::string&)>& notice, SaveChoice choice, const std::string& state);
    // Zapisy, które gracz miał w RetroArchu urządzenia, zanim zagrał w tę grę z EmuStart.
    [[nodiscard]] ClientResult<void> adopt_device_saves(const api::RuntimeResolution& runtime, SaveGame game);
    // Nic nie używa zapisów, a zapisy przerwanej gry są już na swoim miejscu.
    [[nodiscard]] bool saves_idle() const;
    // Android: gra, której emulator może być nadal otwarty w tle (system tego nie mówi); jej zapisów nie
    // zmienia nic poza jej uruchomieniem. Na Windows pusta.
    [[nodiscard]] ClientResult<std::string> held_game();
    // Folder, w którym leży `saves`: obok programu, a na Androidzie we wspólnej pamięci z emulatorami.
    [[nodiscard]] std::filesystem::path saves_root() const;
    // Start, czekanie na całe drzewo procesów i zapis sesji.
    [[nodiscard]] ClientResult<PlayResult> run(const std::string& game_id, const std::filesystem::path& exe,
                                               const std::vector<std::wstring>& args,
                                               const std::filesystem::path& cwd,
                                               GameShortcuts* shortcuts = nullptr,
                                               const infra::EnvVars& env = {});

    Session* session_;
    PackageInstaller* installer_;
    db::Database* db_;
    infra::PlayLog log_;
    SaveSync saves_;
    std::string account_problem_;    // dlaczego zapisy zostały w starym folderze (8-85)
    std::optional<SaveGame> shown_;  // ostatnio pokazany ekran zapisów
    GameMenu menu_;
    std::function<bool()> stopping_;
    std::function<std::string()> gog_catalog_;
    std::function<std::optional<RaAccount>()> achievements_;
};

}  // namespace es::cli::app
