#include "es/ui/app_state.hpp"

#include "es/cli/infra/client_db.hpp"

#include <QCursor>
#include <QGuiApplication>
#include <QQmlEngine>

#include <system_error>

namespace es::ui {

AppState::AppState(QObject* parent) : QObject(parent) {}

AppState* AppState::instance() {
    static auto* state = new AppState();  // żyje do końca procesu, właściciel: C++ (nie silnik QML)
    return state;
}

AppState* AppState::create(QQmlEngine* /*qml*/, QJSEngine* /*js*/) {
    AppState* s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    return s;
}

void AppState::setTv(bool tv) {
    if (tv == tv_) {
        return;
    }
    tv_ = tv;
    // TV: kursor ukryty; kliknięcie pada działa tylko na element z fokusem (SPECIFICATION §11).
    if (QGuiApplication::instance() != nullptr) {
        if (tv_) {
            QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
        } else {
            QGuiApplication::restoreOverrideCursor();
        }
    }
    emit tvChanged();
}

void AppState::setNotice(const QString& notice) {
    if (notice != notice_) {
        notice_ = notice;
        emit noticeChanged();
    }
}

void AppState::setLibrary(std::vector<api::LibraryItem> items) {
    sources_.rebuild(items);
    library_.setItems(std::move(items));
    setNotice(library_.items().empty() ? QStringLiteral("Biblioteka jest pusta.") : QString());
}

void AppState::loadFromRoot(const std::filesystem::path& root) {
    const auto file = root / "data" / "client.sqlite";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        setLibrary({});
        setNotice(QStringLiteral("Ten komputer nie jest jeszcze połączony z serwerem."));
        return;
    }
    auto db = cli::infra::open_client_db(file);
    if (!db) {
        setLibrary({});
        setNotice(QStringLiteral("Nie da się otworzyć biblioteki: ") +
                  QString::fromStdString(db.error().message));
        return;
    }
    cli::infra::LibraryCache cache(*db);
    auto items = cache.all();
    if (!items) {
        setLibrary({});
        setNotice(QStringLiteral("Nie da się odczytać biblioteki: ") +
                  QString::fromStdString(items.error().message));
        return;
    }
    setLibrary(std::move(*items));
}

}  // namespace es::ui
