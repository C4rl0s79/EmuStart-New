#pragma once

// Stan aplikacji widoczny z QML (singleton `AppState`): modele biblioteki i profil prezentacji. Jedno drzewo
// widoków, dwa profile (SPECIFICATION §11): w TV kursor ukryty, a mysz nie steruje (widoki wyłączają obsługę
// myszy).

#include "es/ui/library_model.hpp"

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <filesystem>

namespace es::ui {

class AppState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(es::ui::LibraryModel* library READ library CONSTANT)
    Q_PROPERTY(es::ui::SourcesModel* sources READ sources CONSTANT)
    Q_PROPERTY(bool tv READ tv WRITE setTv NOTIFY tvChanged)
    // Komunikat zamiast biblioteki (np. brak rejestracji); pusty = biblioteka gotowa.
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)

public:
    // Jedna instancja na proces (aplikacja i testy wypełniają ją przed załadowaniem QML). Konstruktor jest
    // prywatny: przy publicznym domyślnym QML tworzy własną, pustą instancję zamiast wołać `create`.
    static AppState* instance();
    static AppState* create(QQmlEngine*, QJSEngine*);

    [[nodiscard]] LibraryModel* library() noexcept { return &library_; }
    [[nodiscard]] SourcesModel* sources() noexcept { return &sources_; }
    [[nodiscard]] bool tv() const noexcept { return tv_; }
    void setTv(bool tv);
    [[nodiscard]] QString notice() const { return notice_; }

    void setLibrary(std::vector<api::LibraryItem> items);
    // Biblioteka z `<root>/data/client.sqlite`; brak bazy albo błąd → pusta biblioteka i komunikat.
    void loadFromRoot(const std::filesystem::path& root);

signals:
    void tvChanged();
    void noticeChanged();

private:
    explicit AppState(QObject* parent = nullptr);
    void setNotice(const QString& notice);

    LibraryModel library_;
    SourcesModel sources_;
    bool tv_ = false;
    QString notice_;
};

}  // namespace es::ui
