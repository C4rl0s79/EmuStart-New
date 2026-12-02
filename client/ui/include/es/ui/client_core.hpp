#pragma once

// Rdzeń klienta na wątku roboczym (ARCHITECTURE §5): sieć, `client.sqlite` (jedyny piszący) i długie operacje
// (instalacja, gra) nigdy na wątku UI. Polecenia przychodzą kolejką Qt, wyniki wracają sygnałami; postęp co ≥
// 250 ms.

#include "es/api/dto.hpp"
#include "es/cli/app/game_actions.hpp"
#include "es/cli/app/library_sync.hpp"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace es::ui {

using LibraryItems = std::shared_ptr<const std::vector<api::LibraryItem>>;

class ClientCore : public QObject {
    Q_OBJECT

public:
    explicit ClientCore(QObject* parent = nullptr);
    ~ClientCore() override;

    // Ustawiane z wątku UI bez kolejki (anulowanie trwającej instalacji).
    void requestCancel() noexcept { cancel_ = true; }

public slots:
    void start(const QString& root);
    void enroll(const QString& link, const QString& login, const QString& password,
                const QString& deviceName);
    void openGame(qint64 gameId);
    void install(qint64 gameId);
    void play(qint64 gameId);
    void uninstall(qint64 gameId);

signals:
    // phase: "enroll" (brak rejestracji), "ready", "offline" (biblioteka z bazy, serwer niedostępny).
    void phaseChanged(const QString& phase, const QString& message);
    void libraryLoaded(const es::ui::LibraryItems& items);
    void enrollFailed(const QString& message);
    // `state`: none / installing / installed; `package` pusty = brak pakietu.
    void gameLoaded(const QVariantMap& game);
    void jobProgress(const QString& title, double done, double total);
    void jobFinished(bool ok, const QString& message);

private:
    void openSession();
    void publishLibrary();
    void pumpEvents();
    [[nodiscard]] std::optional<cli::app::GameView> view(qint64 gameId);
    void runJob(const QString& title, qint64 gameId,
                const std::function<cli::app::ClientResult<void>(const cli::app::GameView&,
                                                                 const cli::app::InstallOptions&)>& op);

    std::filesystem::path root_;
    std::unique_ptr<cli::infra::ClientRoot> client_root_;
    std::unique_ptr<cli::app::Session> session_;
    std::unique_ptr<db::Database> db_;
    std::unique_ptr<cli::infra::LibraryCache> cache_;
    std::unique_ptr<cli::app::LibrarySync> sync_;
    std::unique_ptr<cli::app::PackageInstaller> installer_;
    std::unique_ptr<cli::app::Launcher> launcher_;
    std::unique_ptr<cli::app::GameActions> actions_;
    std::unique_ptr<net::EventsClient> events_;
    std::optional<std::int64_t> published_rev_;
    std::chrono::steady_clock::time_point next_connect_{};
    QTimer* pump_ = nullptr;
    std::atomic<bool> cancel_{false};
};

}  // namespace es::ui

Q_DECLARE_METATYPE(es::ui::LibraryItems)
