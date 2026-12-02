#pragma once

// Stan aplikacji widoczny z QML (singleton `AppState`): modele biblioteki, profil prezentacji, faza
// połączenia, bieżąca gra i zadanie. Jedno drzewo widoków, dwa profile (SPECIFICATION §11): w TV kursor
// ukryty, a mysz nie steruje. Polecenia idą kolejką do `ClientCore` na wątku roboczym; QML nigdy nie blokuje
// (ARCHITECTURE §5).

#include "es/ui/client_core.hpp"
#include "es/ui/library_model.hpp"

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QThread>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

namespace es::ui {

class AppState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(es::ui::LibraryModel* library READ library CONSTANT)
    Q_PROPERTY(es::ui::SourcesModel* sources READ sources CONSTANT)
    Q_PROPERTY(bool tv READ tv WRITE setTv NOTIFY tvChanged)
    // Komunikat zamiast biblioteki (np. serwer niedostępny); pusty = brak.
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)
    // "loading", "enroll", "ready", "offline"; bez rdzenia (testy QML) od razu "ready".
    Q_PROPERTY(QString phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(QString enrollError READ enrollError NOTIFY enrollErrorChanged)
    Q_PROPERTY(bool enrolling READ enrolling NOTIFY enrollingChanged)
    // Gra z ekranu szczegółów (z serwera): gameId, title, description, package, state.
    Q_PROPERTY(QVariantMap game READ game NOTIFY gameChanged)
    Q_PROPERTY(bool jobActive READ jobActive NOTIFY jobChanged)
    Q_PROPERTY(QString jobTitle READ jobTitle NOTIFY jobChanged)
    Q_PROPERTY(double jobDone READ jobDone NOTIFY jobChanged)
    Q_PROPERTY(double jobTotal READ jobTotal NOTIFY jobChanged)
    // Wynik ostatniego zadania (błąd albo pusty).
    Q_PROPERTY(QString jobMessage READ jobMessage NOTIFY jobChanged)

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

    [[nodiscard]] LibraryModel* library() noexcept { return &library_; }
    [[nodiscard]] SourcesModel* sources() noexcept { return &sources_; }
    [[nodiscard]] bool tv() const noexcept { return tv_; }
    void setTv(bool tv);
    [[nodiscard]] QString notice() const { return notice_; }
    [[nodiscard]] QString phase() const { return phase_; }
    [[nodiscard]] QString enrollError() const { return enroll_error_; }
    [[nodiscard]] bool enrolling() const noexcept { return enrolling_; }
    [[nodiscard]] QVariantMap game() const { return game_; }
    [[nodiscard]] bool jobActive() const noexcept { return job_active_; }
    [[nodiscard]] QString jobTitle() const { return job_title_; }
    [[nodiscard]] double jobDone() const noexcept { return job_done_; }
    [[nodiscard]] double jobTotal() const noexcept { return job_total_; }
    [[nodiscard]] QString jobMessage() const { return job_message_; }

    void setLibrary(std::vector<api::LibraryItem> items);
    // Rdzeń klienta dla `<root>` na wątku roboczym (aplikacja; testy QML go nie uruchamiają).
    void startCore(const std::filesystem::path& root);

    Q_INVOKABLE void enroll(const QString& link, const QString& login, const QString& password,
                            const QString& deviceName);
    Q_INVOKABLE void openGame(qint64 gameId);
    Q_INVOKABLE void install(qint64 gameId);
    Q_INVOKABLE void play(qint64 gameId);
    Q_INVOKABLE void uninstall(qint64 gameId);
    Q_INVOKABLE void cancelJob();
    Q_INVOKABLE [[nodiscard]] QString defaultDeviceName() const;

signals:
    void tvChanged();
    void noticeChanged();
    void phaseChanged();
    void enrollErrorChanged();
    void enrollingChanged();
    void gameChanged();
    void jobChanged();

private:
    explicit AppState(QObject* parent = nullptr);
    void setNotice(const QString& notice);
    void setPhase(const QString& phase);
    template <class F>
    void post(F&& f);

    LibraryModel library_;
    SourcesModel sources_;
    bool tv_ = false;
    QString notice_;
    QString phase_ = QStringLiteral("ready");
    QString enroll_error_;
    bool enrolling_ = false;
    QVariantMap game_;
    bool job_active_ = false;
    QString job_title_;
    double job_done_ = 0;
    double job_total_ = 0;
    QString job_message_;
    QThread worker_;
    ClientCore* core_ = nullptr;
};

}  // namespace es::ui
