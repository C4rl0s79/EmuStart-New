#pragma once

// Animacja albo zwykły obraz z pliku (7-28), zamiast `AnimatedImage`: klatki dekoduje wspólna pula wątków, a
// wątek okna tylko podmienia gotowy obraz. Gdy procesor nie nadąża, zwalnia animacja, nie okno.

#include <QDeadlineTimer>
#include <QImage>
#include <QQuickItem>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace es::ui {

class MotionView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(bool atTop MEMBER at_top_ NOTIFY placed)        // przy górnej krawędzi pola
    Q_PROPERTY(bool atBottom MEMBER at_bottom_ NOTIFY placed)  // przy dolnej; bez obu na środku
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)      // pierwsza klatka jest
    Q_PROPERTY(int shownFrames READ shownFrames NOTIFY frameShown)
    Q_PROPERTY(qreal paintedWidth READ paintedWidth NOTIFY placed)
    Q_PROPERTY(qreal paintedHeight READ paintedHeight NOTIFY placed)

public:
    explicit MotionView(QQuickItem* parent = nullptr);

    [[nodiscard]] QUrl source() const { return source_; }
    void setSource(const QUrl& source);
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    void setPaused(bool paused);
    [[nodiscard]] bool ready() const noexcept { return !shown_.isNull(); }
    [[nodiscard]] int shownFrames() const noexcept { return frames_; }
    [[nodiscard]] qreal paintedWidth() const { return painted().width(); }
    [[nodiscard]] qreal paintedHeight() const { return painted().height(); }

signals:
    void sourceChanged();
    void pausedChanged();
    void readyChanged();
    void frameShown();
    void placed();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
    struct Reel;  // otwarty plik; naraz używa go najwyżej jedno zadanie
    struct Frame {
        QImage image;
        int delay = 0;  // ms do następnej; 0 = obraz nieruchomy
    };
    [[nodiscard]] static Frame decode(Reel& reel);
    [[nodiscard]] QRectF painted() const;
    void request();
    void arrived(const std::shared_ptr<Reel>& reel, const Frame& frame);
    void play();
    void show();

    QUrl source_;
    std::shared_ptr<Reel> reel_;
    QImage shown_;
    Frame next_;
    QTimer timer_;
    QDeadlineTimer due_;
    int frames_ = 0;
    bool paused_ = false;
    bool at_top_ = false;
    bool at_bottom_ = false;
    bool busy_ = false;   // klatka jest dekodowana
    bool still_ = false;  // obraz nieruchomy albo plik nie do odczytania: nic więcej do dekodowania
    bool fresh_ = false;  // nowy obraz czeka na wysłanie do karty
};

}  // namespace es::ui
