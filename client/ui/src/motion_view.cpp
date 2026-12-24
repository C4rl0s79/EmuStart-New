#include "es/ui/motion_view.hpp"

#include "es/imgdec/image_decoder.hpp"

#include <QFuture>
#include <QImageReader>
#include <QPromise>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <tuple>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace es::ui {

namespace {

constexpr int kFastest = 16;  // klatki bez podanego czasu albo szybsze niż ekran

// Połowa rdzeni: reszta zostaje dla okna, pobierania i przygotowania animacji.
QThreadPool& pool() {
    static QThreadPool threads;
    static const bool once = [] {
        threads.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 8));
        return true;
    }();
    std::ignore = once;
    return threads;
}

// Klatki liczą wydajne rdzenie, okno i reszta programu mieszczą się na pozostałych.
void use_fast_cores() {
#ifdef _WIN32
    static const std::uint64_t mask = imgdec::fast_cores(imgdec::system_cores());
    thread_local const bool once = mask == 0 || SetThreadAffinityMask(GetCurrentThread(), mask) != 0;
    std::ignore = once;
#endif
}

}  // namespace

struct MotionView::Reel {
    QString path;
    std::unique_ptr<QImageReader> reader;
};

MotionView::MotionView(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &MotionView::show);
    connect(this, &MotionView::placed, this, &QQuickItem::update);
}

void MotionView::setSource(const QUrl& source) {
    if (source == source_) {
        return;
    }
    source_ = source;
    const bool was = ready();
    timer_.stop();
    shown_ = {};
    next_ = {};
    frames_ = 0;
    busy_ = still_ = false;
    reel_ = source.isLocalFile() ? std::make_shared<Reel>(Reel{source.toLocalFile(), nullptr}) : nullptr;
    request();
    emit sourceChanged();
    if (was) {
        emit readyChanged();
        emit placed();
    }
}

void MotionView::setPaused(bool paused) {
    if (paused != paused_) {
        paused_ = paused;
        play();
        emit pausedChanged();
    }
}

MotionView::Frame MotionView::decode(Reel& reel) {
    // Drugi przebieg: koniec pliku, więc od początku. Błąd na pierwszej klatce kończy odtwarzanie.
    for (int pass = 0; pass < 2; ++pass) {
        const bool first = reel.reader == nullptr;
        if (first) {
            reel.reader = std::make_unique<QImageReader>(reel.path);
        }
        QImage image;
        if (reel.reader->read(&image)) {
            const bool moves = reel.reader->supportsAnimation() && reel.reader->imageCount() != 1;
            const int delay = moves ? std::max(kFastest, reel.reader->nextImageDelay()) : 0;
            // Format karty już tutaj: wątek rysujący niczego nie przelicza.
            image.convertTo(image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied
                                                    : QImage::Format_RGB32);
            return {std::move(image), delay};
        }
        reel.reader.reset();
        if (first) {
            break;
        }
    }
    return {};
}

void MotionView::request() {
    if (reel_ == nullptr || busy_ || still_ || !next_.image.isNull()) {
        return;
    }
    busy_ = true;
    auto promise = std::make_shared<QPromise<Frame>>();
    // Kontekst `this`: po usunięciu elementu wynik przepada.
    promise->future().then(this, [this, reel = reel_](const Frame& frame) { arrived(reel, frame); });
    pool().start([promise, reel = reel_] {
        use_fast_cores();
        promise->start();
        // Trzyma go już tylko to zadanie i jego wynik: element ma inny plik albo go nie ma.
        promise->addResult(reel.use_count() > 2 ? decode(*reel) : Frame{});
        promise->finish();
    });
}

void MotionView::arrived(const std::shared_ptr<Reel>& reel, const Frame& frame) {
    if (reel != reel_) {
        return;  // w międzyczasie inny plik
    }
    busy_ = false;
    still_ = frame.delay == 0;
    if (frame.image.isNull()) {
        return;
    }
    next_ = frame;
    if (shown_.isNull()) {
        show();  // pierwsza klatka od razu, także w czasie pauzy
    } else {
        play();
    }
}

void MotionView::play() {
    if (paused_ || !isVisible()) {
        timer_.stop();
    } else if (!next_.image.isNull()) {
        timer_.start(static_cast<int>(std::max<qint64>(0, due_.remainingTime())));
    } else {
        request();
    }
}

void MotionView::show() {
    if (next_.image.isNull()) {
        return;
    }
    const QSize before = shown_.size();
    shown_ = std::exchange(next_.image, {});
    fresh_ = true;
    // Spóźnione klatki przesuwają następne: bez nadrabiania.
    due_ = QDeadlineTimer(next_.delay, Qt::PreciseTimer);
    ++frames_;
    update();
    emit frameShown();
    if (before.isEmpty()) {
        emit readyChanged();
    }
    if (before != shown_.size()) {
        emit placed();
    }
    play();
}

QRectF MotionView::painted() const {
    if (shown_.isNull() || width() <= 0 || height() <= 0) {
        return {};
    }
    const QSizeF size = QSizeF(shown_.size()).scaled(this->size(), Qt::KeepAspectRatio);
    const qreal gap = height() - size.height();
    return {QPointF((width() - size.width()) / 2, at_top_ ? 0 : at_bottom_ ? gap : gap / 2), size};
}

void MotionView::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size()) {
        emit placed();
    }
}

void MotionView::itemChange(ItemChange change, const ItemChangeData& value) {
    if (change == ItemVisibleHasChanged) {
        play();
    }
    QQuickItem::itemChange(change, value);
}

QSGNode* MotionView::updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/) {
    auto* node = static_cast<QSGImageNode*>(old);
    const QRectF rect = painted();
    if (rect.isEmpty()) {
        delete node;
        return nullptr;
    }
    if (node == nullptr) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        fresh_ = true;
    }
    if (std::exchange(fresh_, false)) {
        node->setTexture(window()->createTextureFromImage(shown_));
    }
    node->setRect(rect);
    return node;
}

}  // namespace es::ui
