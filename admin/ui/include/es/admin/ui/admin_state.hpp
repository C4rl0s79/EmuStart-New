#pragma once

// Stan okna es-admin (singleton `AdminState` w module QML `EsAdmin`): sekcje panelu jako listy map dla QML,
// wywołania `AdminClient` na wątku roboczym (pipe jest synchroniczny), zdarzenia `/admin/events` w drugim
// wątku → odświeżenie sekcji i postęp zadań. Bez logiki biznesowej: każdą operację wykonuje serwer
// (ARCHITECTURE §8).

#include "es/admin/admin_client.hpp"
#include "es/admin/refresh_gate.hpp"

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QQmlEngine>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <atomic>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <thread>

namespace es::admin::ui {

class AdminWorker;

class AdminState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // "connecting", "ready", "offline"
    Q_PROPERTY(QString connection READ connection NOTIFY connectionChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    // Sekcje: lista map z polami jak w admin-local.yaml (id, login, …).
    Q_PROPERTY(QVariantList requests READ requests NOTIFY requestsChanged)
    Q_PROPERTY(QVariantList users READ users NOTIFY usersChanged)
    Q_PROPERTY(QVariantList codes READ codes NOTIFY codesChanged)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
    Q_PROPERTY(QVariantList settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap secrets READ secrets NOTIFY secretsChanged)
    Q_PROPERTY(QVariantList roots READ roots NOTIFY rootsChanged)
    Q_PROPERTY(QVariantList goggames READ goggames NOTIFY goggamesChanged)
    Q_PROPERTY(QVariantList gogextras READ gogextras NOTIFY gogextrasChanged)
    Q_PROPERTY(QVariantList emulators READ emulators NOTIFY emulatorsChanged)
    Q_PROPERTY(QVariantList platforms READ platforms NOTIFY platformsChanged)
    // BIOS-y (6b-9b): pliki potrzebne emulatorom; `biosFolder` = folder na serwerze, pusty = nie wybrano.
    Q_PROPERTY(QVariantList bios READ bios NOTIFY biosChanged)
    Q_PROPERTY(QString biosFolder READ biosFolder NOTIFY biosChanged)
    // Nieużywane pliki (8-102); `unusedInfo`: held, count, size.
    Q_PROPERTY(QVariantList unused READ unused NOTIFY unusedChanged)
    Q_PROPERTY(QVariantMap unusedInfo READ unusedInfo NOTIFY unusedChanged)
    // Kopie zapasowe (6b-17); `backupInfo`: folder, running, error.
    Q_PROPERTY(QVariantList backup READ backup NOTIFY backupChanged)
    Q_PROPERTY(QVariantMap backupInfo READ backupInfo NOTIFY backupChanged)
    // Konto GOG serwera: state, stateText, userId, owned, ingested, refreshed, nextCheck, error.
    Q_PROPERTY(QVariantMap gog READ gog NOTIFY gogChanged)
    // Strona logowania GOG z ostatniego `gogLoginStart` (QML otwiera ją w przeglądarce); pusta = brak
    // logowania.
    Q_PROPERTY(QString gogLoginUrl READ gogLoginUrl NOTIFY gogLoginUrlChanged)
    // Opis trwającego wywołania (np. „Łączę z GOG”); pusty = panel na nic nie czeka.
    Q_PROPERTY(QString busyText READ busyText NOTIFY busyChanged)
    // Trwająca praca serwera (zadania queued/running/paused/retry_wait): lista `{text}` z opisem, fazą,
    // postępem i szacowanym czasem; odświeżana co sekundę (wymaganie: zawsze widać, co się robi i kiedy
    // skończy).
    Q_PROPERTY(QVariantList activity READ activity NOTIFY activityChanged)
    // Bieżące zadanie (prawa połowa belki, 5c-27): title, detail, amount, speed, eta, fraction, productId;
    // puste = nic nie trwa. `currentLogo`: `image://gog/<id>` po wczytaniu logo gry, pusty = brak (tytuł
    // zamiast logo).
    Q_PROPERTY(QVariantMap current READ current NOTIFY currentChanged)
    Q_PROPERTY(QString currentLogo READ currentLogo NOTIFY currentLogoChanged)
    // Ostatni utworzony kod (code, link, expiresAt) do pokazania raz.
    Q_PROPERTY(QVariantMap newCode READ newCode NOTIFY newCodeChanged)
    Q_PROPERTY(QVariantList web READ web NOTIFY webChanged)          // zaproszenia i połączenia Google
    Q_PROPERTY(QVariantMap listen READ listen NOTIFY listenChanged)  // address, port, localOnly, addresses
    Q_PROPERTY(QVariantMap update READ update NOTIFY updateChanged)  // version, available, failed (8-3)
    Q_PROPERTY(QVariantMap webInfo READ webInfo NOTIFY webChanged)   // googleReady, redirectUri
    Q_PROPERTY(QVariantMap newInvite READ newInvite NOTIFY newInviteChanged)

public:
    static AdminState* instance();
    static AdminState* create(QQmlEngine*, QJSEngine*);
    AdminState(const AdminState&) = delete;
    AdminState& operator=(const AdminState&) = delete;
    AdminState(AdminState&&) = delete;
    AdminState& operator=(AdminState&&) = delete;
    ~AdminState() override;

    [[nodiscard]] QString connection() const { return connection_; }
    [[nodiscard]] QString message() const { return message_; }
    [[nodiscard]] QVariantList requests() const { return requests_; }
    [[nodiscard]] QVariantList users() const { return users_; }
    [[nodiscard]] QVariantList codes() const { return codes_; }
    [[nodiscard]] QVariantList devices() const { return devices_; }
    [[nodiscard]] QVariantList jobs() const { return jobs_; }
    [[nodiscard]] QVariantList settings() const { return settings_; }
    [[nodiscard]] QVariantMap secrets() const { return secrets_; }
    [[nodiscard]] QVariantList roots() const { return roots_; }
    [[nodiscard]] QVariantList goggames() const { return goggames_; }
    [[nodiscard]] QVariantList gogextras() const { return gogextras_; }
    [[nodiscard]] QVariantList emulators() const { return emulators_; }
    [[nodiscard]] QVariantList platforms() const { return platforms_; }
    [[nodiscard]] QVariantList bios() const { return bios_; }
    [[nodiscard]] QString biosFolder() const { return bios_folder_; }
    [[nodiscard]] QVariantList unused() const { return unused_; }
    [[nodiscard]] QVariantMap unusedInfo() const { return unused_info_; }
    [[nodiscard]] QVariantList backup() const { return backup_; }
    [[nodiscard]] QVariantMap backupInfo() const { return backup_info_; }
    [[nodiscard]] QVariantMap newCode() const { return new_code_; }
    [[nodiscard]] QVariantList web() const { return web_rows_; }
    [[nodiscard]] QVariantMap listen() const { return listen_; }
    [[nodiscard]] QVariantMap update() const { return update_; }
    [[nodiscard]] QVariantMap webInfo() const { return web_; }
    [[nodiscard]] QVariantMap newInvite() const { return new_invite_; }
    [[nodiscard]] QVariantMap gog() const { return gog_; }
    [[nodiscard]] QString gogLoginUrl() const { return gog_login_url_; }
    [[nodiscard]] QString busyText() const { return busy_text_; }
    [[nodiscard]] QVariantList activity() const { return activity_; }
    [[nodiscard]] QVariantMap current() const { return current_; }
    [[nodiscard]] QString currentLogo() const { return current_logo_; }
    // Obraz dla dostawcy `image://gog` (wątek ładowania obrazów QML).
    [[nodiscard]] QImage logoImage() const;
    // Szacunek czasu z tempa postępu od początku fazy (testy QML wołają bezpośrednio).
    Q_INVOKABLE static QString etaText(qint64 done0, qint64 done, qint64 total, qint64 elapsedMs);
    // Komunikat po SYNCHRONIZUJ LISTĘ / SPRAWDŹ BUILDY: `jobs` < 0 = błąd (`status` HTTP, 0 = brak
    // połączenia).
    Q_INVOKABLE static QString gogSyncText(bool check, int jobs, int status, const QString& error);
    // Lista gier GOG: stan po polsku i rozmiar („—” bez wersji).
    Q_INVOKABLE static QString gogGameText(const QString& state, const QString& error);
    // Zadania po polsku: stan i przyczyna błędu bez szczegółów technicznych (treść z serwera zostaje w
    // logach).
    Q_INVOKABLE static QString jobStateText(const QString& state);
    // Kiedy ruszy czekające zadanie: data i godzina; puste = termin już minął albo nieznany.
    Q_INVOKABLE static QString jobStartText(qint64 next);
    Q_INVOKABLE static QString jobNoteText(const QString& detail);
    // `gog.auto_download`: 0 nic, 1 tylko aktualizacje pobranych, 2 wszystkie posiadane.
    Q_INVOKABLE static QString autoDownloadText(int mode);
    Q_INVOKABLE static QString sizeText(qint64 bytes);
    // Sekcje panelu zależne od rodzaju zadania (odświeżane w trakcie i po końcu zadania).
    Q_INVOKABLE static QStringList sectionsFor(const QString& kind);

    // Łączy z serwerem na wątku roboczym (aplikacja; testy QML podstawiają dane przez `setSection`).
    void start(std::wstring pipe, std::filesystem::path server_image);
    void stop();  // przed wyjściem z `main`: `instance()` nie jest niszczone
    // Testy QML: dane sekcji bez serwera; wywołania akcji trafiają wtedy do `lastAction`.
    Q_INVOKABLE void setSection(const QString& name, const QVariantList& items);
    Q_PROPERTY(QString lastAction READ lastAction NOTIFY lastActionChanged)
    [[nodiscard]] QString lastAction() const { return last_action_; }

    Q_INVOKABLE void refresh(const QString& section);
    // Otwarta sekcja: odświeżana sama co `kShownRefreshMs`, bez przycisku (zmiany przychodzą też spoza
    // panelu).
    Q_INVOKABLE void showSection(const QString& section);
    Q_INVOKABLE void decide(qint64 requestId, bool allow);
    Q_INVOKABLE void createUser(const QString& login, const QString& password, bool admin);
    Q_INVOKABLE void setDisabled(qint64 userId, bool disabled);
    Q_INVOKABLE void createCode(qint64 userId);
    Q_INVOKABLE void createInvite(const QString& email, const QString& login);
    Q_INVOKABLE void removeWeb(qint64 id, bool invite);  // zaproszenie albo połączenie konta z Google
    Q_INVOKABLE void revokeCode(qint64 codeId);
    Q_INVOKABLE void revokeDevice(qint64 deviceId);
    Q_INVOKABLE void deleteUnused();
    // Emulatory (6b-9a): sprawdzenie wydań, zgoda (`sha256` z wiersza), `reject`/`revoke`, nowszy rdzeń.
    Q_INVOKABLE void checkEmulators();
    Q_INVOKABLE void approveEmulator(const QString& id, qint64 releaseId, const QString& sha256);
    Q_INVOKABLE void emulatorAction(const QString& id, qint64 releaseId, const QString& action);
    Q_INVOKABLE void updateCore(const QString& core);
    // `key` z listy `options` platformy; pusty = kolejność z katalogu.
    Q_INVOKABLE void setPlatformEmulator(const QString& id, const QString& key);
    Q_INVOKABLE void scanPlatform(const QString& id);
    Q_INVOKABLE void setBiosFolder(const QString& path);
    Q_INVOKABLE void setBackupFolder(const QString& path);
    Q_INVOKABLE void runBackup();
    Q_INVOKABLE void refreshBios();  // po dołożeniu plików do folderu: nowy pakiet dla klientów
    // Stan wiersza: `version` = wersja dla klientów (pusta = brak), `pending` = czekająca (pusta = brak).
    Q_INVOKABLE static QString emulatorText(const QString& version, const QString& pending,
                                            const QString& hold, bool manualCore);
    Q_INVOKABLE void jobAction(qint64 jobId, const QString& action);
    Q_INVOKABLE void purgeJobs(bool cancelQueued);
    Q_INVOKABLE void cancelGogChecks();
    Q_INVOKABLE void setSetting(const QString& key, int value);
    // Sekrety serwera (DPAPI): zapis (wartość nie trafia do lastAction ani komunikatów) i usunięcie.
    Q_INVOKABLE void saveSecret(const QString& name, const QString& value);
    Q_INVOKABLE void deleteSecret(const QString& name);
    Q_INVOKABLE void saveIgdbKey(const QString& id, const QString& secret);  // obie części naraz
    Q_INVOKABLE void deleteIgdbKey();
    Q_INVOKABLE void checkIgdb();                         // rozpoznawanie gier od razu
    Q_INVOKABLE void importGoogleJson(const QUrl& file);  // zapis danych OAuth i zniszczenie pliku
    Q_INVOKABLE void reloadServer();
    Q_INVOKABLE void saveListen(const QString& address, int port);
    Q_INVOKABLE void restartServer();
    Q_INVOKABLE void checkServerUpdate();
    Q_INVOKABLE void installServerUpdate();
    Q_INVOKABLE void setAutoDownload(int mode);
    // `download`, `check`, `repair`, `delete` dla gry z sekcji „Gry GOG”.
    Q_INVOKABLE void gogGameAction(const QString& productId, const QString& action);
    // Zbiorcze uruchomienie pobierania z planu aktualizacji (jedna sekwencja bez fali odświeżeń).
    Q_INVOKABLE void gogDownloadBatch(const QStringList& productIds);
    // Extras GOG (5c-12): POBIERZ (`download`) albo POMIŃ pozycji, na stałe.
    Q_INVOKABLE void gogExtraDecision(const QString& productId, const QString& extraId, bool download);
    Q_INVOKABLE void gogLoginStart();
    // `url` = wklejony adres końcowy z `code=`; nie trafia do `lastAction` ani komunikatów.
    Q_INVOKABLE void gogLoginFinish(const QString& url);
    Q_INVOKABLE void gogSync(const QString& job);
    Q_INVOKABLE void gogDisconnect();
    // Ręczna weryfikacja magazynu GOG (`gog_verify`, 5b-4a).
    Q_INVOKABLE void gogVerify();
    // Folder extras GOG na dysku serwera (5b-5), wybrany przyciskiem FOLDER EXTRAS.
    Q_INVOKABLE void setExtrasFolder(const QString& path);
    // `kind` = "gog" albo "roms"; `path` = ścieżka na dysku serwera.
    Q_INVOKABLE void addRoot(const QString& kind, const QString& path);
    Q_INVOKABLE void scanRoot(qint64 rootId);
    Q_INVOKABLE void forgetMissing(qint64 rootId);
    Q_INVOKABLE void deleteRoot(qint64 rootId);
    // Przejęcie archiwum GogGui z korzenia `gog` (5b-2).

signals:
    void connectionChanged();
    void messageChanged();
    void requestsChanged();
    void usersChanged();
    void codesChanged();
    void devicesChanged();
    void jobsChanged();
    void settingsChanged();
    void secretsChanged();
    void rootsChanged();
    void goggamesChanged();
    void gogextrasChanged();
    void emulatorsChanged();
    void platformsChanged();
    void biosChanged();
    void unusedChanged();
    void backupChanged();
    void newCodeChanged();
    void listenChanged();
    void updateChanged();
    void webChanged();
    void newInviteChanged();
    void gogChanged();
    void gogLoginUrlChanged();
    void busyChanged();
    void lastActionChanged();
    void activityChanged();
    void currentChanged();
    void currentLogoChanged();

private:
    explicit AdminState(QObject* parent = nullptr);
    void setMessage(const QString& m);
    template <class F>
    void post(F&& f, const QString& testAction, const QString& busyText = QStringLiteral("Czekam na serwer"));
    void applySection(const QString& name, const QVariantList& items);
    void eventsLoop();
    void applyJobEvent(qint64 id, const QString& state, qint64 done, qint64 total, const QString& kind,
                       const QString& phase, const QString& target, qint64 next, bool finished);
    void flushJobs();
    void rebuildActivity();
    void loadLogo(const QString& product_id);
    void setLogo(const QString& product_id, const QByteArray& bytes);
    void decorateJobs();  // pola do wyświetlenia: tytuł gry z `goggames_`, stan, postęp, uwagi
    void liveRefresh(const QString& kind, bool finished);

    QString connection_ = QStringLiteral("connecting");
    QString message_;
    QVariantMap web_, new_invite_;
    QVariantList web_rows_;
    QVariantList requests_, users_, codes_, devices_, jobs_, settings_, roots_, goggames_, gogextras_,
        emulators_, platforms_, bios_, backup_, unused_;
    QVariantMap unused_info_, backup_info_, listen_, update_;
    QString bios_folder_;
    QVariantMap new_code_;
    QVariantMap secrets_;
    QVariantMap gog_;
    QString gog_login_url_;
    QString gog_login_id_;
    QString busy_text_;
    QVariantList activity_;
    QVariantMap current_;
    QString current_logo_;
    mutable QMutex logo_mu_;
    QImage logo_;  // pod `logo_mu_`: czyta go wątek ładowania obrazów
    int logo_seq_ = 0;
    qint64 logo_asked_ = 0;  // ostatnia prośba o logo (ms); gra bez logo: ponowna co 30 s
    struct Track {
        qint64 since = 0;  // początek fazy (ms)
        qint64 done0 = 0;  // postęp na początku fazy
        QString phase;
    };
    std::map<qint64, Track> track_;  // zadanie → początek bieżącej fazy (szacunek czasu)
    void quietRefresh(const QString& section, bool again);
    RefreshGate quiet_;
    std::map<QString, qint64> refreshed_;  // sekcja → ostatnie odświeżenie na żywo (ms)
    QTimer tick_;
    QTimer shown_tick_;
    QTimer jobs_flush_;
    QTimer busy_delay_;
    QString pending_busy_text_;
    QString shown_;
    QSet<qint64> locally_cancelled_jobs_;
    bool pending_jobs_activity_ = false;
    int pending_ = 0;  // wywołania wysłane do wątku roboczego, jeszcze nie zakończone
    QString last_action_;
    QThread worker_;
    AdminWorker* core_ = nullptr;
    std::wstring pipe_;
    std::filesystem::path image_;
    std::thread events_;
    std::future<void> events_end_;
    std::atomic<bool> stopping_{false};
};

}  // namespace es::admin::ui
