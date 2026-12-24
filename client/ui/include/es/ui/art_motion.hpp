#pragma once
// Animacje w bibliotece (7-12): widok zgłasza widoczne grafiki, tu powstaje kolejka przygotowania i pliki w
// `data/images/ruch`. Stan na wątku okna; pobieranie i `es-imgdec` w puli.
#include "es/ui/art_browser.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QUrl>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace es::ui {

class ArtMotion : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool on READ on NOTIFY changed)          // ustawienie gracza
    Q_PROPERTY(bool active READ active NOTIFY changed)  // okno aktywne i nie trwa gra
    Q_PROPERTY(int preparing READ preparing NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)  // odświeża `file` i `may` w QML

public:
    explicit ArtMotion(QObject* parent = nullptr);
    ~ArtMotion() override;
    ArtMotion(const ArtMotion&) = delete;
    ArtMotion& operator=(const ArtMotion&) = delete;
    ArtMotion(ArtMotion&&) = delete;
    ArtMotion& operator=(ArtMotion&&) = delete;

    // `dir` w Backend = katalog animacji.
    void setBackend(std::function<ArtBrowser::Backend()> make);
    void setChoices(std::vector<cli::app::ArtSync::Own> own);
    void setOn(bool on);
    void setActive(bool active);
    void setLimit(std::uintmax_t bytes) { limit_ = bytes; }
    void retry();  // znowu jest połączenie: nieudane jeszcze raz

    [[nodiscard]] bool on() const noexcept { return on_; }
    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] int preparing() const noexcept { return static_cast<int>(queue_.size()) + running_; }
    [[nodiscard]] int revision() const noexcept { return revision_; }

    // Czy ta grafika może się ruszać: wybór gracza albo samodzielnie szukane tło.
    Q_INVOKABLE bool may(const QString& gameId, const QString& kind) const;
    Q_INVOKABLE QUrl file(const QString& gameId, const QString& kind) const;
    // Widok ponawia, dopóki grafika jest widoczna; zgłoszenie bez ponowienia wygasa.
    Q_INVOKABLE void want(const QString& gameId, const QString& title, int year, const QString& kind);

signals:
    void changed();

private:
    struct Choice {
        api::ArtProvider provider;
        std::string ref;
    };
    struct Item {
        QString key;
        cli::app::ArtGame game;
        std::optional<Choice> choice;  // brak = szukanie tła
        int side = 0;
        qint64 seen = 0;
    };
    void pump();
    void bump();
    // Gotowy plik; pusta ścieżka = nie ma animacji albo się nie udało.
    [[nodiscard]] static std::filesystem::path prepare(const ArtBrowser::Backend& b, const Item& item,
                                                       const std::set<std::filesystem::path>& own,
                                                       std::uintmax_t limit);

    std::function<ArtBrowser::Backend()> make_;
    std::shared_ptr<const ArtBrowser::Backend> backend_;
    QHash<QString, Choice> chosen_;
    std::vector<cli::app::ArtSync::Own> own_;
    std::set<QString> still_;  // tło statyczne wybrane ręcznie
    QHash<QString, QUrl> ready_;
    QHash<QString, qint64> failed_;  // do kiedy nie próbować
    std::vector<Item> queue_;        // ostatnio zgłoszone na końcu
    std::set<QString> busy_;
    QElapsedTimer clock_;
    std::uintmax_t limit_ = std::uintmax_t{2} << 30U;
    int running_ = 0;
    int revision_ = 0;
    int generation_ = 0;  // wynik sprzed zmiany wyborów jest pomijany
    bool on_ = true;
    bool active_ = true;
    QThreadPool pool_;  // na końcu: niszczona pierwsza, czeka na zadania
};

}  // namespace es::ui
