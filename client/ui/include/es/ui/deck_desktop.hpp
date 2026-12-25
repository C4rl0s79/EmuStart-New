#pragma once

// Pulpit Windows dla Decka (8-14): okna tuż nad tapetą, obszar roboczy ekranu i ikona przy zegarze.

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <memory>
#include <vector>

class QWindow;

namespace es::ui {

// Drugie uruchomienie programu: działający pokazuje swoje okno. false = Deck nie działa.
bool show_running_client();

class DeckDesktop : public QObject {
    Q_OBJECT
    QML_ELEMENT
    // Główny ekran: obszar bez paska zadań, całość i klucz zapamiętanych wymiarów („2560x1440@1.25”).
    Q_PROPERTY(QRect area MEMBER area_ NOTIFY areaChanged)
    Q_PROPERTY(QRect screen MEMBER screen_ NOTIFY areaChanged)
    Q_PROPERTY(QString screenKey MEMBER screen_key_ NOTIFY areaChanged)
    // Nad oknami programów zamiast tuż nad pulpitem; nie wtedy, gdy coś zajmuje cały ekran.
    Q_PROPERTY(bool topmost MEMBER topmost_ WRITE setTopmost NOTIFY topmostChanged)

public:
    explicit DeckDesktop(QObject* parent = nullptr);
    ~DeckDesktop() override;
    DeckDesktop(const DeckDesktop&) = delete;
    DeckDesktop& operator=(const DeckDesktop&) = delete;
    DeckDesktop(DeckDesktop&&) = delete;
    DeckDesktop& operator=(DeckDesktop&&) = delete;

    // Okno tuż nad pulpitem; od teraz pilnowane, gdy Explorer podniesie pulpit.
    Q_INVOKABLE void pin(QObject* window);
    // Menu systemowe przy kursorze: {label, id, checked, main, items}; pusta nazwa = kreska. Wybór daje
    // `chosen`.
    Q_INVOKABLE void popup(const QVariantList& items);
    // Dymek przy ikonie obok zegara.
    Q_INVOKABLE void notice(const QString& text);
    void setTopmost(bool on);
    Q_INVOKABLE [[nodiscard]] bool hovered(QObject* window, int margin) const;

signals:
    void areaChanged();
    void topmostChanged();
    void openRequested();
    void menuRequested();
    void chosen(const QString& id);

private:
    struct Tray;
    void measure();
    void guard(bool all);

    std::vector<QPointer<QWindow>> pinned_;
    QRect area_;
    QRect screen_;
    QString screen_key_;
    bool topmost_ = false;
    QTimer timer_;
    std::unique_ptr<Tray> tray_;
};

}  // namespace es::ui
