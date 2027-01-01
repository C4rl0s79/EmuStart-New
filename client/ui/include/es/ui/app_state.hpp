#pragma once

// Stan aplikacji widoczny z QML (singleton `AppState`): modele biblioteki, profil prezentacji, faza
// połączenia, bieżąca gra i zadanie. Jedno drzewo widoków, dwa profile (SPECIFICATION §11): w TV kursor
// ukryty, a mysz nie steruje. Polecenia idą kolejką do `ClientCore` na wątku roboczym; QML nigdy nie blokuje
// (ARCHITECTURE §5).

#include "es/cli/app/eta.hpp"
#include "es/ui/art_browser.hpp"
#include "es/ui/art_motion.hpp"
#include "es/ui/autostart.hpp"
#include "es/ui/client_core.hpp"
#include "es/ui/game_queue.hpp"
#include "es/ui/library_model.hpp"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <functional>
#include <optional>
#include <utility>

namespace es::ui {

class AppState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(es::ui::LibraryModel* library READ library CONSTANT)
    Q_PROPERTY(es::ui::LibraryNavigation* navigation READ navigation CONSTANT)
    Q_PROPERTY(es::ui::SourcesModel* sources READ sources CONSTANT)
    // Deck (8-14): gry zainstalowane na tym komputerze w otwartej zakładce i zakładki: key, label, games,
    // logo, series, picture. Puste przy wyłączonym Decku.
    Q_PROPERTY(es::ui::LibraryModel* deck READ deck CONSTANT)
    Q_PROPERTY(QVariantList deckTabs READ deckTabs NOTIFY deckTabsChanged)
    // Start razem z Windows (8-16); po odmowie systemu zostaje false.
    Q_PROPERTY(bool autostart READ autostart WRITE setAutostart NOTIFY autostartChanged)
    Q_PROPERTY(es::ui::ArtBrowser* art READ art CONSTANT)
    Q_PROPERTY(es::ui::ArtMotion* motion READ motion CONSTANT)
    Q_PROPERTY(bool tv READ tv WRITE setTv NOTIFY tvChanged)
    // Telefon i tablet: widok TV obsługiwany palcem. Zapisywalne dla testów.
    Q_PROPERTY(
        bool board READ board WRITE setBoard NOTIFY boardChanged)  // tablet: lista i siatka zamiast widoku TV
    Q_PROPERTY(bool touch READ touch WRITE setTouch NOTIFY tvChanged)
    // Czy klikanie działa: na pulpicie mysz, na telefonie palec; w TV steruje tylko pad.
    Q_PROPERTY(bool pointer READ pointer NOTIFY tvChanged)
    // Komunikat zamiast biblioteki (np. serwer niedostępny); pusty = brak.
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)
    // "loading", "enroll", "ready", "offline"; bez rdzenia (testy QML) od razu "ready".
    Q_PROPERTY(QString phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(QString enrollError READ enrollError NOTIFY enrollErrorChanged)
    Q_PROPERTY(bool handheld READ onHandheld CONSTANT)                        // telefon albo tablet
    Q_PROPERTY(bool foldersAsk MEMBER folders_ask_ NOTIFY foldersAskChanged)  // gra czeka na wybór folderów
    Q_PROPERTY(bool storageAsk READ storageAsk NOTIFY storageAskChanged)      // gra czeka na zgodę na pliki
    Q_PROPERTY(bool enrolling READ enrolling NOTIFY enrollingChanged)
    Q_PROPERTY(bool enrollWaiting READ enrollWaiting NOTIFY enrollingChanged)  // na zgodę administratora
    Q_PROPERTY(QVariantMap installCost READ installCost WRITE setInstallCost NOTIFY installCostChanged)
    // Ekran rejestracji otwarty z Ustawień: można wrócić do dotychczasowego serwera.
    Q_PROPERTY(bool enrollOptional READ enrollOptional NOTIFY phaseChanged)
    // Gra z ekranu szczegółów (z serwera): gameId, title, description, package, state.
    Q_PROPERTY(QVariantMap game READ game NOTIFY gameChanged)
    Q_PROPERTY(QString gameMenu READ gameMenu NOTIFY gameMenuChanged)
    // Pytanie, które zapisy gry wczytać (6c-2); pusta = brak pytania.
    Q_PROPERTY(QVariantMap saveConflict READ saveConflict WRITE setSaveConflict NOTIFY saveConflictChanged)
    // Ekran „Zapisy” (6c-3): gameId, message (błąd), slot, slots [{states, at}], states i trash [{name,
    // number, at, picture, free}], versions [{kind, id, at, device}]; pusta = wczytywanie.
    Q_PROPERTY(QVariantMap saves READ saves WRITE setSaves NOTIFY savesChanged)
    // 8-71: {} = nic, `running`, `error` albo plan (gry, rozmiar, miejsce, folder).
    Q_PROPERTY(QVariantMap batocera READ batocera WRITE setBatocera NOTIFY batoceraChanged)
    Q_PROPERTY(QVariantMap systemEmulators READ systemEmulators WRITE setSystemEmulators NOTIFY
                   systemEmulatorsChanged)
    Q_PROPERTY(QVariantMap emuSettings READ emuSettings WRITE setEmuSettings NOTIFY emuSettingsChanged)
    Q_PROPERTY(bool jobActive READ jobActive NOTIFY jobChanged)
    // Gra, której dotyczy trwające zadanie; puste = całego programu albo praca w tle.
    Q_PROPERTY(QString jobGame READ jobGame NOTIFY jobChanged)
    Q_PROPERTY(QString jobGameTitle READ jobGameTitle NOTIFY jobChanged)
    Q_PROPERTY(bool jobBackground READ jobBackground NOTIFY jobChanged)
    Q_PROPERTY(QString jobTitle READ jobTitle NOTIFY jobChanged)
    Q_PROPERTY(double jobDone READ jobDone NOTIFY jobChanged)
    Q_PROPERTY(double jobTotal READ jobTotal NOTIFY jobChanged)
    // Jednostka jobDone/jobTotal: "bytes" albo "items".
    Q_PROPERTY(QString jobUnit READ jobUnit NOTIFY jobChanged)
    // Sekundy do końca bieżącego etapu; −1 = jeszcze nieznane.
    Q_PROPERTY(double jobEta READ jobEta NOTIFY jobChanged)
    // Wynik ostatniego zadania (błąd albo pusty).
    Q_PROPERTY(QString jobMessage READ jobMessage NOTIFY jobChanged)
    // Kolejka zadań gier (8-66): `ClientCore::queueLoaded`.
    Q_PROPERTY(QVariantList queue READ queue NOTIFY queueChanged)
    // Ustawienia: profile (desktop/tv), interval (daily/weekly), policy (ask/auto).
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    // Znane pady w kolejności graczy: `id`, `name`, `player` (0 = niepodłączony).
    Q_PROPERTY(QVariantList pads READ pads NOTIFY padsChanged)
    // Rodzaj ostatnio używanego pada: `xbox`, `ps`, `nintendo`.
    Q_PROPERTY(QString padKind MEMBER pad_kind_ NOTIFY padKindChanged)
    Q_PROPERTY(bool padActive MEMBER pad_active_ NOTIFY padKindChanged)  // ostatnio użyto pada, nie palca
    // Wszystkie systemy i sklepy biblioteki do wyboru widocznych (6b-18): key, label, games, shown.
    Q_PROPERTY(QVariantList artSources READ artSources NOTIFY artSourcesChanged)
    // Klucze na innych komputerach (8-65): pola jak w `ClientCore::vaultLoaded`.
    Q_PROPERTY(QVariantMap vault READ vault NOTIFY vaultChanged)
    Q_PROPERTY(QVariantMap deviceEnroll READ deviceEnroll NOTIFY deviceEnrollChanged)
    // RetroAchievements: `user`, `found` ({family, label, user}), `checking`, `message`, `failed`.
    // Gracze na tym komputerze (6d-1): lista do wyboru i bieżący {name, pin, others}.
    Q_PROPERTY(QVariantList players READ players NOTIFY playersChanged)
    Q_PROPERTY(QString playersMessage READ playersMessage NOTIFY playersChanged)
    Q_PROPERTY(QVariantMap player READ player NOTIFY playerChanged)
    Q_PROPERTY(QVariantMap achievements READ achievements NOTIFY achievementsChanged)
    Q_PROPERTY(QVariantList systems READ systems NOTIFY systemsChanged)
    // Foldery gier (8-37): dir.games i dir.roms {path, custom, free}, message, failed.
    Q_PROPERTY(QVariantMap folders READ folders WRITE setFolders NOTIFY foldersChanged)
    // Ostatnie błędy, najnowszy pierwszy: {at, text, details}.
    Q_PROPERTY(QVariantList problems READ problems NOTIFY problemsChanged)
    Q_PROPERTY(QString updatesSummary READ updatesSummary NOTIFY updatesSummaryChanged)
    // Program (8-1): wersja tego i nowsza z serwera (pusta = brak) z rozmiarem pobrania.
    Q_PROPERTY(QString programVersion READ programVersion CONSTANT)
    Q_PROPERTY(QString newVersion READ newVersion NOTIFY newVersionChanged)
    Q_PROPERTY(double newVersionBytes READ newVersionBytes NOTIFY newVersionChanged)
    // Zgłoszenia urządzeń dla konta admin (id, login, deviceName); puste = brak albo nie admin.
    Q_PROPERTY(bool admin READ admin NOTIFY adminChanged)  // konto administratora w sieci domowej (8-70)
    Q_PROPERTY(QVariantList pendingDevices READ pendingDevices NOTIFY pendingDevicesChanged)

public:
    // Jedna instancja na proces (aplikacja i testy wypełniają ją przed załadowaniem QML). Konstruktor jest
    // prywatny: przy publicznym domyślnym QML tworzy własną, pustą instancję zamiast wołać `create`.
    static AppState* instance();
    static AppState* create(QQmlEngine*, QJSEngine*);
    AppState(const AppState&) = delete;
    AppState& operator=(const AppState&) = delete;
    AppState(AppState&&) = delete;
    AppState& operator=(AppState&&) = delete;
    ~AppState() override;
    bool eventFilter(QObject* watched, QEvent* event) override;

    [[nodiscard]] LibraryModel* library() noexcept { return &library_; }
    [[nodiscard]] LibraryNavigation* navigation() noexcept { return &navigation_; }
    [[nodiscard]] SourcesModel* sources() noexcept { return &sources_; }
    [[nodiscard]] LibraryModel* deck() noexcept { return &deck_; }
    [[nodiscard]] QVariantList deckTabs() const { return deck_tabs_; }
    Q_INVOKABLE void showDeckTab(const QString& key);
    // 8-54: `by` = -1 wcześniej, 1 później, 0 = znowu według dat; `deck` = w otwartej zakładce Decka.
    Q_INVOKABLE void moveInSeries(const QString& gameId, int by, bool deck = false);
    Q_INVOKABLE void setDeckMoving(bool on);  // okładki w otwartym panelu mogą się ruszać
    [[nodiscard]] bool autostart() const;
    void setAutostart(bool on);
    Q_INVOKABLE void setInstalled(const QStringList& ids);
    Q_INVOKABLE void setPlayed(const QVariantMap& played);
    [[nodiscard]] ArtBrowser* art() noexcept { return &art_; }
    [[nodiscard]] ArtMotion* motion() noexcept { return &motion_; }
    [[nodiscard]] bool tv() const noexcept { return tv_; }
    void setTv(bool tv);
    [[nodiscard]] bool touch() const noexcept { return touch_; }
    void setTouch(bool touch);
    [[nodiscard]] bool board() const noexcept { return board_; }
    void setBoard(bool board);
    [[nodiscard]] bool pointer() const noexcept { return !tv_ || touch_; }
    // Przycisk na ekranie zamiast przycisku pada (`Input.press`).
    Q_INVOKABLE void pressKey(int key);
    // `--tv`: profil TV bez względu na ustawienie.
    void forceTv() {
        force_tv_ = true;
        setTv(true);
    }
    [[nodiscard]] QString notice() const { return notice_; }
    [[nodiscard]] QString phase() const { return phase_; }
    [[nodiscard]] QString enrollError() const { return enroll_error_; }
    [[nodiscard]] static bool onHandheld() noexcept;
    [[nodiscard]] bool enrolling() const noexcept { return enrolling_; }
    [[nodiscard]] bool enrollOptional() const noexcept { return enroll_optional_; }
    [[nodiscard]] QVariantMap game() const { return game_; }
    [[nodiscard]] bool jobActive() const noexcept { return job_active_; }
    [[nodiscard]] QString jobGame() const { return job_game_; }
    [[nodiscard]] QString jobGameTitle() const { return job_game_title_; }
    // Dane albo błąd strony gry (8-35): odpowiedź o grze, której ekran już nie pokazuje, jest pomijana.
    void takeGame(const QVariantMap& game);
    void failGame(const QString& gameId, const QString& message);
    [[nodiscard]] bool jobBackground() const noexcept { return job_background_; }
    [[nodiscard]] QString jobTitle() const { return job_title_; }
    [[nodiscard]] double jobDone() const noexcept { return job_done_; }
    [[nodiscard]] double jobTotal() const noexcept { return job_total_; }
    [[nodiscard]] double jobEta() const noexcept { return job_eta_; }
    [[nodiscard]] QString jobUnit() const { return job_unit_; }
    [[nodiscard]] QString jobMessage() const { return job_message_; }
    [[nodiscard]] QVariantList queue() const { return queue_; }
    Q_INVOKABLE void setQueue(const QVariantList& jobs);  // także dla testów ekranu
    [[nodiscard]] QVariantMap settings() const { return settings_; }
    [[nodiscard]] QVariantList pads() const { return pads_; }
    Q_INVOKABLE void setPads(const QVariantList& connected);
    Q_INVOKABLE void movePad(const QString& id, int index);
    [[nodiscard]] QVariantList systems() const;
    // Źródła grafik: id, label, about, keyPage, ready, checking, message, failed (7-4).
    [[nodiscard]] QVariantList artSources() const { return art_sources_; }
    [[nodiscard]] QVariantMap vault() const { return vault_; }
    Q_INVOKABLE void setVault(const QVariantMap& state);
    [[nodiscard]] QVariantMap deviceEnroll() const { return device_enroll_; }
    [[nodiscard]] QVariantList players() const { return players_; }
    [[nodiscard]] QString playersMessage() const { return players_message_; }
    [[nodiscard]] QVariantMap player() const { return player_; }
    [[nodiscard]] bool relaunch() const noexcept { return relaunch_; }
    // Kończy wątek roboczy i zamyka bazę, zanim ruszy następny proces.
    // Po limicie wątek działa dalej (trwa gra albo zapytanie do serwera) i kończy go koniec procesu.
    void stopCore(QDeadlineTimer limit = QDeadlineTimer(QDeadlineTimer::Forever));
    [[nodiscard]] QVariantMap achievements() const { return achievements_; }
    // Menu nad działającą grą (6b-21): "" / "basic" / "states".
    [[nodiscard]] QString gameMenu() const { return game_menu_; }
    [[nodiscard]] QVariantMap saveConflict() const { return save_conflict_; }
    void setSaveConflict(const QVariantMap& conflict);
    [[nodiscard]] QVariantMap saves() const { return saves_; }
    [[nodiscard]] QVariantMap emuSettings() const { return emu_settings_; }
    [[nodiscard]] QVariantMap batocera() const { return batocera_; }
    void setBatocera(const QVariantMap& state);
    [[nodiscard]] QVariantMap systemEmulators() const { return system_emulators_; }
    void setSystemEmulators(const QVariantMap& list);
    void setEmuSettings(const QVariantMap& settings);
    void setSaves(const QVariantMap& saves);
    [[nodiscard]] QString updatesSummary() const { return updates_summary_; }
    [[nodiscard]] QVariantMap folders() const { return folders_; }
    void setFolders(const QVariantMap& folders);
    [[nodiscard]] QVariantList problems() const { return problems_; }
    // Tekst dla administratora, bez sekretów.
    Q_INVOKABLE [[nodiscard]] QString problemsText() const;
    Q_INVOKABLE void copyProblems() const;
    Q_INVOKABLE void openFolders();
    Q_INVOKABLE void showFolder(const QString& key) const;  // w Eksploratorze
    Q_INVOKABLE void connectNow();
    // Bez filtrów, wyszukiwania i „Pokazuj gry”; ukryte platformy i serie zostają ukryte.
    Q_INVOKABLE void resetView();
    [[nodiscard]] QString programVersion() const;
    [[nodiscard]] QString newVersion() const { return new_version_; }
    [[nodiscard]] double newVersionBytes() const noexcept { return new_version_bytes_; }
    Q_INVOKABLE void setNewVersion(const QString& version, double bytes);
    [[nodiscard]] bool admin() const { return admin_; }
    Q_INVOKABLE void setAdmin(bool admin);
    [[nodiscard]] QVariantList pendingDevices() const { return pending_devices_; }
    // Testy QML: zgłoszenia i ustawienia bez rdzenia.
    Q_INVOKABLE void setPendingDevices(const QVariantList& items);
    Q_INVOKABLE void setPhase(const QString& phase);
    Q_INVOKABLE void setGameMenu(const QString& menu);
    Q_INVOKABLE void setJobProgress(const QString& title, double done, double total, const QString& unit,
                                    bool background = false);
    Q_INVOKABLE void setJobFinished(bool ok, const QString& message);
    void setSettings(const QVariantMap& settings);
    Q_INVOKABLE void setArtSources(const QVariantList& sources);
    Q_INVOKABLE void setPlayers(const QVariantList& players, const QString& message = {});
    Q_INVOKABLE void setPlayer(const QVariantMap& player);
    Q_INVOKABLE void choosePlayer(qint64 id, const QString& pin);
    Q_INVOKABLE void newPlayer();
    Q_INVOKABLE void setPin(const QString& pin, const QString& old = {});
    Q_INVOKABLE void removePlayer(qint64 id = 0);
    // Program uruchamia się od nowa z wyborem gracza.
    Q_INVOKABLE void changePlayer();
    Q_INVOKABLE void setAchievements(const QVariantMap& state);

    // `whole`: cała biblioteka, gdy `items` to tylko zainstalowane; serie Decka.
    void setLibrary(std::vector<api::LibraryItem> items,
                    const std::vector<api::LibraryItem>* whole = nullptr);
    void setGroups(std::shared_ptr<const LibraryGroups> groups);
    // Rdzeń klienta dla `<root>` na wątku roboczym (aplikacja; testy QML go nie uruchamiają).
    void startCore(const std::filesystem::path& root, const QString& mode = {});

    Q_INVOKABLE void enroll(const QString& link, const QString& login, const QString& password,
                            const QString& deviceName);
    Q_INVOKABLE void startEnroll();
    Q_INVOKABLE void cancelEnroll();
    Q_INVOKABLE void stopEnroll();
    Q_INVOKABLE void createDeviceEnroll();
    Q_INVOKABLE void copyDeviceEnrollUri() const;
    Q_INVOKABLE void clearDeviceEnroll();
    // "" = pusty, "bad", "code" = wystarczy sam link, "login" = potrzebne login i hasło.
    Q_INVOKABLE [[nodiscard]] static QString linkKind(const QString& link);
    Q_INVOKABLE [[nodiscard]] static QString clipboardText();  // tylko po naciśnięciu „Wklej”
    Q_INVOKABLE void measureInstall(const QString& package, const QStringList& languages,
                                    const QVariant& dlcs, double extrasBytes);
    // Wybór DLC z ekranu jako zwykła lista; brak (undefined) = wszystkie. Tylko w wątku ekranu.
    [[nodiscard]] static std::optional<QStringList> chosenDlcs(const QVariant& dlcs);
    [[nodiscard]] bool enrollWaiting() const noexcept { return enroll_waiting_; }
    [[nodiscard]] bool storageAsk() const { return storage_ask_; }
    // Zgoda systemu na folder gier: `true` otwiera ustawienia, a gra zainstaluje się po powrocie.
    Q_INVOKABLE void answerStorage(bool open);
    Q_INVOKABLE void answerFolders(bool install);
    // Podfoldery `path` na telefonie: `path`, `parent`, `folders`, `roots`.
    Q_INVOKABLE [[nodiscard]] QVariantMap browseFolders(const QString& path) const;
    [[nodiscard]] QVariantMap installCost() const { return install_cost_; }
    void setInstallCost(const QVariantMap& cost);
    Q_INVOKABLE void openGame(const QString& gameId);
    // `languages`: wybór gracza z `game.languages` (pierwszy = główny); pusty = domyślny.
    // `extrasSkipped` / `skipped`: ścieżki z `game.extrasFiles` odznaczone przez gracza.
    // `dlcs`: wybrane DLC (`game.dlcs[].id`); brak (undefined) = wszystkie.
    Q_INVOKABLE void install(const QString& gameId, const QStringList& languages = {},
                             bool withExtras = false, const QStringList& extrasSkipped = {},
                             const QVariant& dlcs = {});
    Q_INVOKABLE void adopt(const QString& gameId);
    // Okno Windows wyboru folderu; `key`: dir.games albo dir.roms.
    Q_INVOKABLE void chooseFolder(const QString& key);
    Q_INVOKABLE void installExtras(const QString& gameId, const QStringList& skipped = {});
    Q_INVOKABLE void chooseExtras(const QString& gameId, const QStringList& skipped);
    // Nowy wybór DLC zainstalowanej gry: brakujące pobrane, odznaczone usunięte z dysku.
    Q_INVOKABLE void chooseDlcs(const QString& gameId, const QStringList& dlcs);
    Q_INVOKABLE void chooseTask(const QString& gameId, const QString& key);
    // Wersja gry z ROM-u: `key` z `game.versions`; pusty = domyślna serwera.
    // Nazwa języka w nim samym, bez kraju („English”, nie „American English”).
    Q_INVOKABLE static QString languageName(const QString& tag);
    Q_INVOKABLE void chooseVersion(const QString& gameId, const QString& key);
    // Emulator gry albo całego systemu: `key` z `game.emulators`; pusty = wybór serwera.
    Q_INVOKABLE void chooseEmulator(const QString& gameId, const QString& key);
    Q_INVOKABLE void openSystemEmulators();
    Q_INVOKABLE void openEmulator(const QString& key);
    Q_INVOKABLE void planExport();
    Q_INVOKABLE void startExport();
    Q_INVOKABLE void stopExport();
    Q_INVOKABLE void chooseSystemEmulator(const QString& system, const QString& key);
    Q_INVOKABLE void hideSystem(const QString& key);
    // Okno „Widoczne systemy”: ukrycia platform, których nie ma teraz w `systems()`, zostają.
    Q_INVOKABLE void showSystems(const QStringList& shown);
    // back / save / load / exit
    Q_INVOKABLE void chooseGameMenu(const QString& key);
    Q_INVOKABLE void repair(const QString& gameId);
    Q_INVOKABLE void update(const QString& gameId);
    Q_INVOKABLE void play(const QString& gameId, const QString& saves = {}, const QString& state = {});
    Q_INVOKABLE void openSaves(const QString& gameId);
    Q_INVOKABLE void openEmuSettings();
    Q_INVOKABLE void restoreEmuSettings(const QString& family, const QString& version);
    // Enter jak z prawdziwej klawiatury (z kodem sprzętowym), po wpisaniu tekstu klawiaturą ekranową.
    Q_INVOKABLE void sendEnter();
    // `what`: slot / number / copy / move / remove / restore / savesVersion / statesVersion.
    Q_INVOKABLE void changeSaves(const QString& gameId, const QString& what, const QString& name,
                                 const QString& value);
    // `extrasRemove`: ścieżki z `game.extrasFiles` do usunięcia; reszta extras zostaje na dysku.
    Q_INVOKABLE void remove(const QString& gameId, bool removeGame, const QStringList& extrasRemove);
    Q_INVOKABLE void cancelJob();
    Q_INVOKABLE void changeQueue(const QString& gameId, const QString& action);
    Q_INVOKABLE void setSetting(const QString& key, const QString& value);
    Q_INVOKABLE void setArtKey(const QString& provider, const QString& key);
    // Grafika z przeglądarki dla gry; pusty `ref` = z powrotem domyślna.
    Q_INVOKABLE void chooseArt(const QString& gameId, const QString& kind, bool animated, const QString& ref);
    Q_INVOKABLE void removeArtKey(const QString& provider);
    Q_INVOKABLE void syncVault();
    Q_INVOKABLE void startVault();
    Q_INVOKABLE void joinVault(const QString& code);
    Q_INVOKABLE void chooseVaultKey(const QString& name, bool mine);
    Q_INVOKABLE void renewVaultCode();
    Q_INVOKABLE void copyVaultCode() const;
    Q_INVOKABLE void hideVaultCode();
    Q_INVOKABLE void leaveVault();
    Q_INVOKABLE void deleteVault(const QString& password);
    Q_INVOKABLE void raLogin(const QString& user, const QString& password);
    Q_INVOKABLE void raUse(const QString& family);  // konto wpisane już w emulatorze
    Q_INVOKABLE void raLogout();
    Q_INVOKABLE void setCollection(const QString& gameId, const QString& name, bool member);
    Q_INVOKABLE void setSeries(const QString& gameId, const QString& mode, const QString& name = {});
    Q_INVOKABLE void checkUpdatesNow();
    Q_INVOKABLE void findSeries();
    Q_INVOKABLE void installProgram();
    Q_INVOKABLE void findDescription(const QString& gameId, const QString& query);
    Q_INVOKABLE void setDescription(const QString& gameId, const QString& title, qint64 id);
    // Wydania gry i, przy niepustym `query`, gry tego samego systemu do połączenia; wynik w `releasesFound`.
    Q_INVOKABLE void findReleases(const QString& gameId, const QString& query);
    // `mode`: auto, alone albo join (wtedy `target`).
    Q_INVOKABLE void setRelease(const QString& releaseId, const QString& mode, const QString& target = {});
    Q_INVOKABLE void decideDevice(qint64 requestId, bool allow);
    Q_INVOKABLE void scanCode();  // kod QR ze strony serwera; wynik w `codeScanned`
    Q_INVOKABLE [[nodiscard]] QString defaultDeviceName() const;

signals:
    void tvChanged();
    void boardChanged();
    void noticeChanged();
    void phaseChanged();
    void enrollErrorChanged();
    void codeScanned(const QString& text, bool failed);  // pusty tekst bez `failed` = rezygnacja
    void enrollingChanged();
    void storageAskChanged();
    void foldersAskChanged();
    void installCostChanged();
    void gameChanged();
    void gameMenuChanged();
    void saveConflictChanged();
    void savesChanged();
    void emuSettingsChanged();
    void systemEmulatorsChanged();
    void batoceraChanged();
    void jobChanged();
    void queueChanged();
    void settingsChanged();
    void padsChanged();
    void padKindChanged();
    void scrolled(double amount);  // `GamepadInput::scrolled`
    void groupsChanged();
    void deckTabsChanged();
    void autostartChanged();
    void playEnded(const QString& gameId, bool ok);
    void updatesSummaryChanged();
    void foldersChanged();
    void problemsChanged();
    void newVersionChanged();
    void coreStarted();
    void installProgramRequested();
    void systemsChanged();
    void artSourcesChanged();
    void vaultChanged();
    void deviceEnrollChanged();
    void playersChanged();
    void playerChanged();
    void achievementsChanged();
    void pendingDevicesChanged();
    void adminChanged();
    void descriptionFound(const QString& gameId, const QVariantMap& found);
    void releasesFound(const QString& gameId, const QVariantMap& found);

private:
    void openEnroll();
    explicit AppState(QObject* parent = nullptr);
    void setNotice(const QString& notice);
    void addProblem(const QString& text);
    template <class F>
    void post(F&& f);

    void rebuildSources();
    void rebuildDeck();
    void rebuildDeckTabs();
    void traceUi();
    void updateMotion();  // animacje stoją w nieaktywnym oknie i w trakcie gry

    LibraryModel library_;
    SourcesModel sources_;
    LibraryNavigation navigation_{library_, sources_};
    LibraryModel deck_;
    std::unique_ptr<LibraryModel> whole_;  // bez serwera: cała biblioteka do serii Decka; brak = `library_`
    QVariantList deck_tabs_;
    QHash<QString, QSet<QString>> deck_series_;  // zakładka serii → jej zainstalowane gry
    QString deck_key_;
    std::shared_ptr<const LibraryGroups> groups_ = std::make_shared<const LibraryGroups>();
    std::map<std::string, std::string> logos_art_;
    QHash<QString, QString> series_art_;
    bool deck_moving_ = false;
    std::optional<Autostart> autostart_;  // brak = testy QML
    QSet<QString> installed_;
    mutable std::optional<QVariantList>
        systems_;  // do najbliższego `systemsChanged`: liczy się z całej biblioteki
    ArtBrowser art_;
    ArtMotion motion_;
    bool tv_ = false;
    bool board_ = false;
    bool touch_ = onHandheld();
    QTimer pointer_time_;   // TV: kursor widać, dopóki mysz się rusza i chwilę potem
    QPointF pointer_at_{};  // system zgłasza ruch także bez zmiany miejsca
    bool force_tv_ = false;
    QString notice_;
    QString phase_ = QStringLiteral("ready");
    QString enroll_error_;
    bool enrolling_ = false;
    bool enroll_waiting_ = false;
    void storageAnswered(Qt::ApplicationState state);
    void showDownload();
    bool storage_ask_ = false;
    bool folders_ask_ = false;
    bool folders_ok_ = false;              // zatwierdzone, bez pytania bazy przy każdej grze
    std::function<void()> after_folders_;  // jak `after_storage_`
    std::function<void()> after_storage_;  // instalacja, o którą gracz prosił przed zgodą
    DownloadNotice download_;
    QVariantMap install_cost_;
    bool enroll_optional_ = false;
    QVariantMap game_;
    QVariantMap save_conflict_;
    QVariantMap saves_;
    QVariantMap emu_settings_;
    QVariantMap system_emulators_;
    QVariantMap batocera_;
    QString game_menu_;
    bool job_active_ = false;
    QString job_title_;
    double job_done_ = 0;
    double job_total_ = 0;
    double job_eta_ = -1;
    QString job_unit_;
    es::cli::app::Eta eta_;
    QElapsedTimer eta_clock_;
    QString job_message_;
    QVariantList queue_;
    bool job_running_ = false;  // zadanie gracza trwa (8-33)
    QString job_game_;
    QString job_game_title_;
    QString asked_game_;
    std::pair<int, int> group_tiles_{0, 0};  // kafle serii i kolekcji w panelu źródeł
    int settings_sent_ = 0;                  // ustawienia w drodze do zapisu
    std::optional<QVariantMap> late_settings_;
    bool job_background_ = false;
    QElapsedTimer message_clock_;
    QVariantMap settings_{{QStringLiteral("profile"), QStringLiteral("desktop")},
                          {QStringLiteral("interval"), QStringLiteral("daily")},
                          {QStringLiteral("policy"), QStringLiteral("ask")}};
    void applyPads(QVariantList known, bool save);
    void mergePads();
    QVariantList pads_;
    QVariantList connected_pads_;
    QString pad_kind_ = QStringLiteral("xbox");
    bool pad_active_ = false;
    QString updates_summary_;
    QVariantMap folders_;
    QVariantList problems_;
    QString new_version_;
    double new_version_bytes_ = 0;
    QVariantList pending_devices_;
    bool admin_ = false;
    QVariantList art_sources_;
    QVariantMap vault_;
    QVariantMap device_enroll_;
    QVariantList players_;
    QString players_message_;
    QVariantMap player_;
    std::filesystem::path account_dir_;
    bool adding_player_ = false;
    bool relaunch_ = false;
    QVariantMap achievements_;
    QThread worker_;
    ClientCore* core_ = nullptr;
};

}  // namespace es::ui
