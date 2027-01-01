#pragma once

// Rdzeń klienta na wątku roboczym (ARCHITECTURE §5): `client.sqlite` i polecenia gracza nigdy na wątku UI, a
// długie zadania (8-33) i zapytania do sieci (8-36) w osobnych wątkach, każdy z własnym połączeniem z bazą.
// Polecenia przychodzą kolejką Qt, wyniki wracają sygnałami; postęp co ≥ 250 ms.

#include "es/api/dto.hpp"
#include "es/cli/app/art_sources.hpp"
#include "es/cli/app/art_sync.hpp"
#include "es/cli/app/batocera_export.hpp"
#include "es/cli/app/client_update.hpp"
#include "es/cli/app/device_approvals.hpp"
#include "es/cli/app/game_actions.hpp"
#include "es/cli/app/gog_elevated.hpp"
#include "es/cli/app/library_sync.hpp"
#include "es/cli/app/media_sync.hpp"
#include "es/cli/app/series_art.hpp"
#include "es/cli/app/series_sync.hpp"
#include "es/cli/app/steam_library.hpp"
#include "es/cli/app/steam_store.hpp"
#include "es/cli/app/system_logos.hpp"
#include "es/cli/app/update_scheduler.hpp"
#include "es/cli/app/vault_sync.hpp"
#include "es/cli/infra/accounts.hpp"
#include "es/net/events_client.hpp"
#include "es/net/public_https.hpp"
#include "es/storage/secret_store.hpp"
#include "es/ui/art_run.hpp"
#include "es/ui/game_queue.hpp"
#include "es/ui/group_tree.hpp"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace es::ui {

using LibraryItems = std::shared_ptr<const std::vector<api::LibraryItem>>;
// Tło (hero) i logo gier z lokalnej kopii: game_id → sha256 (hex); brak wpisu = brak grafiki.
struct LibraryArt {
    std::map<std::string, std::string> hero;
    std::map<std::string, std::string> logo;
    std::vector<cli::app::ArtSync::Own> own;  // dla animacji
};
using LibraryArtPtr = std::shared_ptr<const LibraryArt>;
using LibraryGroupsPtr = std::shared_ptr<const LibraryGroups>;

class ClientCore : public QObject {
    Q_OBJECT

public:
    // `reconnect`: odstęp prób połączenia (testy: krótszy). `elevate`: testy nie pytają Windows o zgodę
    // i nie zmieniają rejestru.
    explicit ClientCore(QObject* parent = nullptr,
                        std::chrono::milliseconds reconnect = std::chrono::seconds(30),
                        std::optional<std::filesystem::path> steam = cli::app::steam_folder(),
                        cli::app::Elevate elevate = cli::app::run_elevated);
    ~ClientCore() override;

    // Ustawiane z wątku UI bez kolejki (anulowanie trwającej instalacji).
    void requestCancel() noexcept { cancel_ = true; }
    // Zamykanie programu: pobieranie zostaje do wznowienia (anulowanie usunęłoby pobrane pliki).
    void requestStop() noexcept { stopping_ = true; }
    // Wybór z menu w grze: wątek roboczy czeka wtedy na koniec gry, więc też flaga atomowa.
    void requestGameMenu(cli::app::GameMenuAction action) noexcept { game_menu_ = action; }

public slots:
    // `mode`: "hidden" = start razem z Windows (bez pytania o gracza, gdy ostatni nie ma PIN-u), "players" =
    // wybór gracza także przy jednym koncie (6d-1).
    void start(const QString& root, const QString& mode = {});
    void choosePlayer(qint64 id, const QString& pin);
    void newPlayer();
    // PIN bieżącego gracza; pusty = bez PIN-u.
    void setPin(const QString& pin, const QString& old = {});  // `old`: dotychczasowy, gdy PIN już jest
    // Usuwa gracza (0 = bieżącego) z tego komputera; program uruchamia się od nowa.
    void removePlayer(qint64 id);
    void enroll(const QString& link, const QString& login, const QString& password,
                const QString& deviceName);
    // Połączenie z serwerem od nowa: ekran rejestracji; plik urządzenia zostaje do udanej rejestracji.
    void startEnroll();
    void cancelEnroll();
    void createDeviceEnroll();
    void changeQueue(const QString& gameId, const QString& action);  // akcje: `GameQueue::change`
    void stopEnroll();                                               // przerywa łączenie, formularz zostaje
    // `dlcs`: gotowa lista, nie QVariant z QML — ten bywa żywym obiektem ekranu i nie wolno go czytać w tym
    // wątku.
    void measureInstall(const QString& package, const QStringList& languages,
                        const std::optional<QStringList>& dlcs, double extrasBytes);
    void openGame(const QString& gameId);
    // `extrasSkipped` / `skipped`: ścieżki plików extras odznaczone przez gracza.
    void install(const QString& gameId, const QStringList& languages, bool withExtras,
                 const QStringList& extrasSkipped, const std::optional<QStringList>& dlcs);
    void adopt(const QString& gameId);
    void installExtras(const QString& gameId, const QStringList& skipped);
    void chooseExtras(const QString& gameId, const QStringList& skipped);
    void chooseDlcs(const QString& gameId, const QStringList& dlcs);
    void chooseTask(const QString& gameId, const QString& key);
    void chooseVersion(const QString& gameId, const QString& key);
    void chooseEmulator(const QString& gameId, const QString& key);
    // Emulatory platform i wybór gracza (8-31); `key` pusty = wybór serwera.
    void openSystemEmulators();
    // 8-71: eksport do Batocery. Najpierw plan z rozmiarem, potem start jako zadanie w tle.
    // 8-72: emulator bez gry; `key` jak w wyborze emulatora.
    void openEmulator(const QString& key);
    void planExport(const QStringList& games);
    void startExport();
    void stopExport() { export_stop_ = true; }  // z dowolnego wątku
    void chooseSystemEmulator(const QString& system, const QString& key);
    void repair(const QString& gameId);
    void update(const QString& gameId);
    // `saves`: "" = zapytaj przy konflikcie zapisów, "local" / "remote" = wybór gracza (6c-2).
    // `state`: szybki zapis, od którego gra ma ruszyć (6c-3).
    void play(const QString& gameId, const QString& saves = {}, const QString& state = {});
    void openSaves(const QString& gameId);
    // Poprzednie ustawienia emulatorów gracza (6d-3).
    void openEmuSettings();
    void restoreEmuSettings(const QString& family, const QString& version);
    void changeSaves(const QString& gameId, const QString& what, const QString& name, const QString& value);
    // Okno odinstalowania: gra (gdy `removeGame`) i wybrane pliki extras; reszta extras zostaje.
    void remove(const QString& gameId, bool removeGame, const QStringList& extrasRemove);
    // Klucze: profile (desktop/tv), updates.check_interval (daily/weekly), updates.apply_policy (ask/auto).
    void setSetting(const QString& key, const QString& value);
    // Klucz dostawcy grafik (7-4): sprawdzony u dostawcy, zapisany w `keys.bin`.
    void setArtKey(const QString& provider, const QString& key);
    void removeArtKey(const QString& provider);
    // Te same klucze na wszystkich komputerach gracza (8-65); wynik w `vaultLoaded`.
    void syncVault();
    void startVault();
    void joinVault(const QString& code);
    void chooseVaultKey(const QString& name, bool mine);
    void renewVaultCode();
    void hideVaultCode();
    void leaveVault();
    void deleteVault(const QString& password);
    void raLogin(const QString& user, const QString& password);
    void raUse(const QString& family);
    void raLogout();
    // Grafika wybrana w przeglądarce (7-6); pusty `ref` = domyślna.
    void chooseArt(const QString& gameId, const QString& kind, bool animated, const QString& provider,
                   const QString& ref);
    // Gra wskazana w serwisie grafik (7-38).
    void rememberArt(const es::cli::app::ArtSync::Matches& changed);
    // Kolekcje i poprawki serii (7-7b): zapis od razu w bazie klienta, na serwer przy połączeniu.
    void setCollection(const QString& gameId, const QString& name, bool member);
    // „auto”, „none” albo „own” z nazwą serii.
    void setSeries(const QString& gameId, const QString& mode, const QString& name);
    void checkUpdatesNow();
    void findSeries();  // serie od nowa z serwera i z Wikidaty (8-84)
    void publishFolders(const QString& message = {}, bool failed = false);
    void confirmFolders();  // foldery pokazane graczowi przed pierwszą instalacją (A2-3)
    void connectNow();      // nie czeka na termin następnej próby
    void wake();            // to samo bez komunikatu: program wrócił na ekran
    void sleep();           // telefon: program zszedł z ekranu, a system odcina mu sieć
    void installProgram(const QStringList& args);
    void decideDevice(qint64 requestId, bool allow);
    // 8-70: tylko administrator; `query` pusta = obecna nazwa, `title` pusty = automatycznie.
    void findDescription(const QString& gameId, const QString& query);
    void setDescription(const QString& gameId, const QString& title, qint64 id);
    void findReleases(const QString& gameId, const QString& query);
    void setRelease(const QString& releaseId, const QString& mode, const QString& target);

signals:
    // Baza otwarta, polecenia przyjmowane (nowa wersja programu potwierdza tym swój start).
    void started();
    // Faza "failed": brak folderu programu albo bazy, `message` = powód; nic poza ponownym startem nie
    // działa. Gracze do wyboru: id, name, pin (czy pyta), last; faza "accounts".
    void playersLoaded(const QVariantList& players, const QString& message);
    // Wybrany gracz: name, pin, others (ilu jest poza nim); `folder` = miejsce jego kluczy.
    void playerOpened(const QVariantMap& player, const QString& folder);
    // Zmiana gracza: program ma się uruchomić od nowa.
    void relaunchRequested();
    // Serwer ma nowszą wersję programu; `bytes` = rozmiar pobrania.
    void programUpdateFound(const QString& version, double bytes);
    // Nowa wersja gotowa do podmiany: program ma się zamknąć.
    void restartRequested();
    // phase: "enroll" (brak rejestracji), "ready", "offline" (biblioteka z bazy, serwer niedostępny).
    void phaseChanged(const QString& phase, const QString& message);
    // `whole`: cała zapisana biblioteka, gdy `items` to tylko zainstalowane (bez serwera, włączony Deck).
    void libraryLoaded(const es::ui::LibraryItems& items, const es::ui::LibraryItems& whole);
    // Tytuły innych wydań gry (8-11), przed `libraryLoaded`.
    void releaseTitlesLoaded(const QHash<QString, QString>& titles);
    void artLoaded(const es::ui::LibraryArtPtr& art);
    void groupsLoaded(const es::ui::LibraryGroupsPtr& groups);
    // Ilustracje serii obecne na dysku (8-6): `title_words` nazwy → plik.
    void seriesArtLoaded(const QHash<QString, QString>& art);
    // Logo platform obecne na dysku: klucz pozycji panelu → SHA-256 pliku.
    void logosLoaded(const QHash<QString, QString>& logos);
    // Zainstalowane i znalezione na dysku (6b-18), po każdej zmianie.
    void installedLoaded(const QStringList& ids);
    void playedLoaded(const QVariantMap& played);  // `LibraryModel::setPlayed`
    void enrollFailed(const QString& message);
    void enrollOpened();
    void enrollWaiting();  // z wątku zadań
    void deviceEnrollReady(const QString& uri, const QString& qrDataUri, int expiresInS);
    void deviceEnrollFailed(const QString& message);
    void installMeasured(const QVariantMap& cost);  // {package, download, disk, free, drive}
    // `state`: none / installing / installed; `package` pusty = brak pakietu.
    // `asked` w danych = gra, o którą pytał ekran (8-35).
    void gameLoaded(const QVariantMap& game);
    void gameFailed(const QString& gameId, const QString& message);
    // unit: "bytes" (pobieranie, instalacja) albo "items" (sztuki, np. grafiki). `background`: praca w tle,
    // przyciski gry zostają dostępne.
    void jobProgress(const QString& title, double done, double total, const QString& unit,
                     bool background = false);
    void jobFinished(bool ok, const QString& message);
    // Zadanie gracza (nie praca w tle) ruszyło albo się skończyło; `gameId` puste = dotyczy programu.
    void jobRunning(bool running, const QString& gameId, const QString& gameTitle);
    // Menu EmuStart nad działającą grą: "" = zamknięte, "states" = z zapisem i wczytaniem stanu, "basic" =
    // bez.
    void gameMenuChanged(const QString& menu);
    // Zapisy gry zmienione tutaj i na innym urządzeniu: gameId, localAt, serverAt (ms), device.
    void saveConflict(const QVariantMap& conflict);
    void savesLoaded(const QVariantMap& saves);
    void emuSettingsLoaded(const QVariantMap& settings);
    void exportChanged(const QVariantMap& state);
    void systemEmulatorsLoaded(const QVariantMap& list);
    // Koniec `play` (8-14); `ok` = gra się zamknęła albo czeka na wybór zapisu.
    void playEnded(const QString& gameId, bool ok);
    void settingsLoaded(const QVariantMap& settings);
    void artSourcesLoaded(const QVariantList& sources);
    // state (unknown, off, waiting, on, locked, missing, conflict, suspicious), busy, code, conflicts
    // ({name, label}), message, failed.
    void vaultLoaded(const QVariantMap& state);
    void adminKnown(bool admin);
    void descriptionFound(const QString& gameId, const QVariantMap& found);
    void releasesFound(const QString& gameId, const QVariantMap& found);
    void artMatchesLoaded(const es::cli::app::ArtSync::Matches& matches);
    void achievementsLoaded(const QVariantMap& state);
    // Wynik sprawdzenia aktualizacji w zdaniu dla gracza.
    void updatesChecked(const QString& summary);
    // Zadania gier po kolei: {game, gameTitle, title, state, percent, started}.
    void queueLoaded(const QVariantList& jobs);
    void unfinishedLoaded(const QStringList& ids);  // wstrzymane instalacje
    // dir.games i dir.roms: {path, custom, free}; message, failed (8-37).
    void foldersLoaded(const QVariantMap& folders);
    // Zgłoszenia urządzeń dla konta admin: id, login, deviceName.
    void pendingDevices(const QVariantList& items);

private:
    void openAccount();
    void publishPlayers(const QString& message = {});
    void publishPlayer();
    void openSession();
    void startLibrarySync();
    void verifyAccount(bool first);
    void showLocalSoon();
    bool mixedServers(const std::string& server);
    bool verifying_account_ = false;
    void enrollNow(const QString& link, const QString& login, const QString& password,
                   const QString& deviceName);
    void checkProgram(bool force);
    void publishLibrary(bool force = false);
    void publishInstalled();
    void scanSteam();
    // Dane gry ze sklepu Steam, gdy ich nie ma albo są stare (8-52); po nich strona gry od nowa. Bez `gameId`
    // następna zainstalowana gra w tle, jedna po drugiej (8-77).
    void askSteamStore(const QString& gameId = {});
    void publishGroups();
    void syncCollections();
    void syncMedia();
    void syncSaves();
    void mediaSlice();
    // Grafiki od dostawców (7-5): po grafikach sklepu i emulatorach, po jednym zapytaniu na przebieg pętli.
    void syncArt();
    void syncPreferences();
    void syncSettings();
    void setPreference(const std::string& key, const QString& value);
    void applyLanguages();
    void restartArt(bool new_key = true);
    void artFailed(const std::string& message);
    void artSlice();
    void stopArt();
    void showArtProgress();
    void stopSeries();
    [[nodiscard]] std::map<std::string, std::string> pictures(api::MediaKind kind);
    void queueLogos(const std::vector<api::LibraryItem>& items);
    void logoSlice();
    void syncSeriesArt();
    void seriesArtSlice();
    void publishSeriesArt();
    void startRuntime();
    // Emulator wybrany przez gracza: teraz albo gdy serwer go ściągnie.
    void fetchChosen(const std::string& key);
    void askChosen();
    void pullSaves();
    void runtimeSlice();
    void pumpEvents();
    void endSession(const QString& message);
    void publishSettings();
    // `message` przy dostawcy `provider`; pusty = bez komunikatu.
    void publishArtSources(const QString& provider = {}, const QString& message = {}, bool failed = false);
    void publishAchievements(const QString& message = {}, bool failed = false);
    void pollPending();
    void catchUp();
    void setOnline(bool online);
    void runScheduler(bool force);
    // Długie zadania (8-33) idą po jednym w osobnym wątku, z własną bazą i usługami; ten wątek zostaje wolny
    // dla poleceń gracza.
    struct Services {
        std::unique_ptr<cli::app::PackageInstaller> installer;
        std::unique_ptr<cli::app::Launcher> launcher;
        std::unique_ptr<cli::app::GogFinalizer> finalizer;
        std::unique_ptr<cli::app::RuntimeProvisioner> provisioner;
        std::unique_ptr<cli::app::GameActions> actions;
    };
    struct Job {
        std::function<void()> work;  // w wątku zadań: tylko `job_` i `job_db_`
        std::function<void()> done;  // z powrotem w tym wątku
        bool background = false;     // ustępuje poleceniom gracza
        bool playing = false;
        QString game;
        QString game_title;
    };
    [[nodiscard]] Services makeServices(db::Database& db);
    // Jedno połączenie z serwerem. Praca w wątkach sieci trzyma swoje, więc nowa sesja nie czeka na starą, a
    // wynik starej przepada (8-36).
    struct Link {
        Link(std::shared_ptr<cli::app::Session> s, db::Database p, db::Database b,
             const std::filesystem::path& data, const std::filesystem::path& account)
            : session(std::move(s)),
              player_db(std::move(p)),
              back_db(std::move(b)),
              cache(back_db),
              sync(*session, cache,
                   [this, folder = account / "kopie-wyborow"] { return copyChoices(back_db, folder); }),
              media(*session, back_db, data / "images"),
              series_art(data / "images", data / "series-art.json") {}
        static cli::app::ClientResult<void> copyChoices(db::Database& db,
                                                        const std::filesystem::path& folder);
        std::shared_ptr<cli::app::Session> session;
        std::atomic<bool> closed{false};
        // Zmiany zapisane w bazie do początku wysyłki idą jedną wysyłką.
        std::atomic<bool> settings_asked{false};
        std::atomic<bool> collections_asked{false};
        db::Database player_db;  // `player_net_`
        Services player;
        db::Database back_db;  // `back_net_`
        Services back;
        cli::infra::LibraryCache cache;
        cli::app::LibrarySync sync;
        cli::app::MediaSync media;
        cli::app::SeriesArt series_art;
        std::unique_ptr<net::EventsClient> events;
    };
    // Wątek zapytań do sieci: po jednym, w kolejności zgłoszeń. Czeka na nie najwyżej następne zapytanie tego
    // samego wątku, nigdy polecenia gracza.
    struct Lane {
        QThread thread;
        QObject* side = nullptr;  // żyje w `thread`
    };
    void away(Lane& lane, std::function<void()> work, std::function<void()> done);
    // `work(Link&)` w wątku `lane`, `done(wynik)` w tym, o ile połączenie jest wciąż to samo.
    template <class Work, class Done>
    void ask(Lane& lane, Work work, Done done);
    // `f`, gdy nic już nie pracuje na danych poprzedniej sesji.
    void settled(std::function<void()> f);
    void opened(const cli::app::ClientResult<std::int64_t>& synced);
    void closeLink();
    [[nodiscard]] static cli::app::ClientResult<cli::app::GameView> viewOf(db::Database& db, Services& s,
                                                                           const std::string& game);
    // Zapis wyboru gracza na serwerze; po nim strona gry od nowa.
    void change(const QString& gameId, std::function<cli::app::ClientResult<void>(Link&)> op);
    void publishGame(const QString& gameId, const cli::app::GameView& v,
                     const std::optional<cli::app::Launcher::GogSavesPlace>& saves);
    void publishSystemEmulators(const cli::app::ClientResult<api::SystemEmulatorList>& list);
    void planMedia(bool first);
    void backupArt();
    void mediaStep(const cli::app::ClientResult<cli::app::MediaSync::Batch>& batch);
    void mediaOver(bool ok, const QString& message, bool quiet = false);
    void queueSeriesArt();
    void seriesArtStep(const cli::app::ClientResult<cli::app::SeriesArt::Got>& got);
    void seriesStep(const SeriesRun::Step& s);
    void artStep(const ArtRun::Step& s);
    void installRuntime(std::vector<api::RuntimePackage> items);
    void exportSlice();
    void exportDone(bool ok, const QString& message);
    [[nodiscard]] std::filesystem::path exportDir() const;
    void keyChecked(const QString& provider, cli::app::KeyCheck r);
    void raChecked(cli::app::KeyCheck r);
    using VaultResult = cli::app::ClientResult<cli::app::VaultSync>;
    // `work` z siecią i liczeniem klucza poza wątkiem poleceń; kolejne prośby czekają na poprzednią. `false`
    // = brak połączenia, komunikat jest już pokazany.
    [[nodiscard]] QString keysBlocked() const;
    bool keysMine(const QString& provider);
    bool vaultDo(std::function<VaultResult(Link&, const cli::app::VaultState&)> work,
                 std::function<void(const VaultResult&)> done);
    void vaultNext();
    void publishVault(const QString& message = {}, bool failed = false);
    void publishEmuSettings(const cli::app::ClientResult<std::vector<cli::app::Launcher::EmuSettings>>& all);
    struct Pumped {
        bool failed = false;  // próba połączenia
        bool connected = false;
        bool unreachable = false;
        bool lost = false;
        bool broken = false;  // `lost` przez sieć, a nie przez wygasły token
        bool revoked = false;
    };
    struct PendingVaultTransfer {
        crypto::SecretKey pairing_key;
        api::VaultBox box;
    };
    [[nodiscard]] static Pumped pump(Link& l);
    void pumped(const Pumped& p);
    void enrolled(const cli::infra::DeviceIdentity& id,
                  std::optional<PendingVaultTransfer> transfer = std::nullopt);
    bool confirmAccount();
    // `f` w tym wątku, gdy żadne zadanie nie trwa; inaczej po nim, w kolejności zgłoszeń.
    void exclusive(std::function<void()> f);
    void nextJob();
    void startJob(Job job);  // tylko z `exclusive`
    [[nodiscard]] bool playerJob() const { return job_running_ && !job_background_; }
    // Zadanie gracza trwa albo czeka w kolejce, np. za pracą w tle. Wstrzymane nie przeszkadza grać.
    [[nodiscard]] bool busy() { return playerJob() || queue_.next() != nullptr; }
    void pumpGames();  // rusza pierwsze niewstrzymane zadanie, gdy wątek zadań jest wolny
    void publishQueue();
    // W czasie gry praca w tle czeka na jej koniec.
    [[nodiscard]] bool resting(void (ClientCore::*slice)());
    void runJob(const QString& title, const QString& gameId,
                std::function<cli::app::ClientResult<void>(const cli::app::GameView&,
                                                           const cli::app::InstallOptions&)>
                    op,
                std::function<void()> after = {}, bool playing = false);
    GameQueue queue_;
    bool games_pumped_ = false;  // `pumpGames` czeka już na wolny wątek
    QString job_title_;          // tytuł zadania na czas po oknie UAC

    std::filesystem::path root_;
    std::unique_ptr<cli::infra::ClientRoot> client_root_;
    std::shared_ptr<cli::app::Session> session_;
    std::shared_ptr<Link> link_;  // brak = ekran rejestracji
    bool link_open_ = false;      // znany wynik pierwszej synchronizacji
    std::unique_ptr<db::Database> db_;
    std::unique_ptr<cli::infra::AccountStore> accounts_;
    // Jedyne miejsce sprawdzania PIN-u (6d-4): pusty wynik = przyjęty, inaczej komunikat.
    [[nodiscard]] QString checkPin(qint64 id, const QString& pin);
    qint64 pin_ready_ = 0;  // stan sprawdzania PIN-u (6d-4)
    std::unique_ptr<cli::infra::LibraryCache> cache_;
    bool media_changed_ = false;
    std::chrono::steady_clock::time_point media_refresh_{};
    bool art_changed_ = false;
    std::chrono::steady_clock::time_point art_refresh_{};
    // Pobieranie grafik porcjami między poleceniami z UI (5e-6).
    std::vector<api::MediaPlanItem> media_queue_;
    std::size_t media_pos_ = 0;
    std::size_t media_done_ = 0;
    std::size_t media_reported_ = 0;
    std::size_t media_downloaded_ = 0;
    int media_rounds_ = 0;
    bool media_running_ = false;
    bool media_busy_ = false;  // porcja albo plan w wątku sieci
    bool media_resynced_ = false;
    std::shared_ptr<ArtRun> art_;
    std::shared_ptr<SeriesRun> series_;
    ArtRun::Step art_step_;  // liczniki po ostatnim kroku
    SeriesRun::Step series_step_;
    QTimer* art_timer_ = nullptr;
    QTimer* steam_timer_ = nullptr;  // ponowne pytanie serwera o serie gier Steam
    bool art_busy_ = false;          // krok w wątku sieci
    bool art_due_ = false;           // zlecone w czasie kroku
    bool series_due_ = false;
    bool series_forget_ = false;                        // następny przebieg serii pyta o wszystko od nowa
    std::chrono::steady_clock::time_point art_resume_;  // przerwa po limicie dostawcy
    cli::app::ArtSync::Pauses art_pauses_;              // dla następnej rundy
    unsigned art_keys_ = 0;                             // rośnie z nowym kluczem
    bool art_over_ = false;                             // grafiki skończone, trwają jeszcze serie
    bool art_chosen_ = false;  // gracz czeka na swoją grafikę: pokazać ją zaraz po pobraniu
    // Logo platform z biblioteki, po jednym na przebieg pętli zdarzeń; błąd kończy do następnej biblioteki.
    std::vector<const cli::app::SystemLogo*> logo_queue_;
    QHash<QString, QString> logos_;
    bool logo_busy_ = false;
    std::int64_t steam_store_rest_ = 0;   // ms: do tej chwili sklep Steam odmawia (limit zapytań)
    QTimer* steam_store_next_ = nullptr;  // przerwa między pytaniami do sklepu
    bool steam_store_busy_ = false;       // trwa pytanie w tle
    bool steam_store_new_ = false;        // lista gier nie pokazuje jeszcze danych pobranych w tle
    std::unique_ptr<net::PublicHttpsClient> logo_http_;  // tylko w `back_net_`
    // Ilustracje serii z serwera, po jednej na przebieg pętli zdarzeń.
    std::unique_ptr<cli::app::SeriesArt> series_art_;
    std::vector<api::SeriesArtItem> series_art_queue_;
    bool series_art_busy_ = false;
    std::size_t series_art_total_ = 0;          // 0 = nic się nie pobiera
    std::optional<storage::SecretStore> keys_;  // brak = plik uszkodzony albo z innego komputera
    bool keys_claimed_ = true;                  // false = mogą być jeszcze poprzedniej osoby
    std::int64_t account_id_ = 0;               // 0 = jeszcze nie wiadomo, czyje to konto
    std::optional<cli::app::VaultStatus> vault_status_;
    std::vector<std::string> vault_conflicts_;
    cli::app::VaultChoices vault_choices_;
    storage::SecretValue vault_code_{""};  // pokazywany, dopóki gracz go nie zapisze
    std::optional<PendingVaultTransfer> pending_vault_transfer_;
    bool vault_busy_ = false;
    std::deque<std::function<void()>> vault_next_;
    es::api::SystemEmulatorList system_emulators_;  // ostatnio pokazane, z nich wybiera gracz
    // Emulatory, rdzenie i BIOS-y w tle, po jednym pakiecie (ADR 0018).
    std::vector<api::RuntimePackage> runtime_queue_;
    std::size_t runtime_pos_ = 0;
    double runtime_done_ = 0;
    double runtime_total_ = 0;
    std::size_t runtime_failed_ = 0;
    QString runtime_error_;
    double runtime_no_space_ = 0;  // bajty pakietów, które się nie zmieściły
    bool runtime_running_ = false;
    QTimer* chosen_timer_ = nullptr;
    std::set<std::string> chosen_;  // pakiety, na które czeka wybór
    int chosen_tries_ = 0;
    cli::app::ExportPlan export_plan_;
    bool exporting_ = false;
    std::atomic<bool> export_stop_{false};
    std::unique_ptr<cli::app::PackageInstaller> installer_;
    std::unique_ptr<cli::app::Launcher> launcher_;
    void publishSaves(const QString& gameId, const QString& message);
    void loadSaves(Link& l, const QString& gameId, const QString& message);
    [[nodiscard]] QString savePicture(const std::filesystem::path& picture);
    std::optional<cli::app::SaveGame> shown_saves_;  // ostatnio pokazany ekran zapisów
    // Plik stanu → rozmiar, czas i gotowy obrazek (pusty = nie ma): stany PS2 mają setki MB. Tylko w
    // `player_net_`.
    std::map<std::filesystem::path, std::tuple<std::uintmax_t, std::filesystem::file_time_type, QString>>
        save_pictures_;
    cli::app::WindowsRegistry registry_;
    cli::app::Elevate elevate_;
    std::weak_ptr<cli::app::ElevatedSession> elevated_;  // sesja podniesienia bieżącej instalacji (5c-23)
    bool connected_ = false;                             // kanał zdarzeń otwarty
    bool pump_busy_ = false;
    std::unique_ptr<cli::infra::UpdateStore> updates_;
    std::map<std::string, cli::app::FoundGame> found_;  // klucz gry → folder bez wpisu w bazie
    std::optional<cli::app::ClientRelease> release_;
    std::chrono::steady_clock::time_point program_check_{};  // następne pytanie o wersję programu
    std::unique_ptr<cli::app::UpdateScheduler> scheduler_;
    bool poll_busy_ = false;
    bool admin_ = true;  // do pierwszego 403 z /devices/pending
    QTimer* hourly_ = nullptr;
    QTimer* pending_ = nullptr;
    QTimer* saves_pull_ = nullptr;  // nowsze zapisy z innych urządzeń
    bool saves_pull_busy_ = false;
    QTimer* steam_ = nullptr;
    std::optional<std::filesystem::path> steam_folder_;
    std::optional<std::int64_t> published_rev_;
    std::optional<api::AccountPreferences> prefs_;       // puste, dopóki serwer nie odpowie
    std::optional<api::AccountPreferences> prefs_next_;  // wysyłane; następna zmiana liczy od nich
    QHash<QString, int> key_try_;  // dostawca → ostatnia zmiana klucza: sprawdzanie starszej nie zapisze
    bool online_ = false;          // bez serwera biblioteka to tylko zainstalowane gry
    std::chrono::steady_clock::time_point next_connect_{};
    std::filesystem::path ps2_found_;  // raz znaleziony, bo szukanie przegląda pamięć urządzenia
    QVariantMap folders_shown_;        // foldery emulatorów, które widzi gracz
    bool asleep_ = false;
    bool stale_pump_ = false;   // próba zaczęta przed powrotem na ekran: jej błąd nic nie mówi o serwerze
    bool stale_media_ = false;  // to samo dla porcji grafik
    std::vector<void (ClientCore::*)()> asleep_slices_;  // praca w tle odłożona do powrotu
    std::chrono::steady_clock::time_point pumped_at_{};  // długa przerwa = komputer albo program był uśpiony
    std::chrono::milliseconds reconnect_base_;
    std::chrono::milliseconds reconnect_;  // rośnie po nieudanych próbach
    bool catch_up_ = false;                // była przerwa: zaległości po połączeniu
    QTimer* pump_ = nullptr;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> yield_game_{false};  // trwające zadanie gry ma się wstrzymać
    std::atomic<bool> stopping_{false};
    std::atomic<bool> enroll_cancel_{false};
    bool enroll_queued_ = false;  // czeka na koniec pracy w tle
    bool just_enrolled_ = false;
    std::atomic<int> measure_{0};
    std::atomic<int> page_{0};  // strona gry, o którą gracz pytał ostatnio
    std::atomic<cli::app::GameMenuAction> game_menu_{cli::app::GameMenuAction::none};
    std::unique_ptr<db::Database> job_db_;
    std::unique_ptr<cli::infra::UpdateStore> job_updates_;
    Services job_;
    std::optional<cli::app::RaAccount> job_account_;  // ustawiane przed zadaniem, czytane w jego wątku
    std::vector<std::string> languages_;
    std::deque<std::function<void()>> job_queue_;
    bool job_running_ = false;
    bool job_background_ = false;
    bool playing_ = false;
    std::atomic<bool> yield_{false};  // ktoś czeka: praca w tle ma się wstrzymać
    QString shown_game_;              // ostatnio otwarta strona gry
    QThread job_thread_;
    QObject* job_side_ = nullptr;  // żyje w `job_thread_`
    Lane player_net_;              // na co patrzy albo co zmienia gracz
    Lane back_net_;                // synchronizacja, grafiki, serie, zdarzenia
};

}  // namespace es::ui

Q_DECLARE_METATYPE(es::ui::LibraryItems)
Q_DECLARE_METATYPE(es::ui::LibraryArtPtr)
Q_DECLARE_METATYPE(es::ui::LibraryGroupsPtr)
