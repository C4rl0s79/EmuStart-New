#include "es/ui/image_provider.hpp"

#include "es/cli/app/system_logos.hpp"

#include <QBuffer>
#include <QColor>
#include <QCryptographicHash>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <functional>
#include <span>
#include <utility>

namespace es::ui {

namespace {

// Czarne i szare napisy na jasne; kolory tylko trochę jaśniejsze, gdy są bardzo ciemne.
void lighten_greys(QImage& image) {
    image = image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));  // NOLINT(*-reinterpret-cast): format ARGB32
        for (QRgb& p : std::span(line, static_cast<std::size_t>(image.width()))) {
            const int hi = std::max({qRed(p), qGreen(p), qBlue(p)});
            const int lo = std::min({qRed(p), qGreen(p), qBlue(p)});
            if (hi - lo < 48) {
                const int v = std::max(hi, 235 - (hi / 4));
                p = qRgba(v, v, v, qAlpha(p));
            } else if (hi < 200) {
                p = qRgba(qRed(p) * 200 / hi, qGreen(p) * 200 / hi, qBlue(p) * 200 / hi, qAlpha(p));
            }
        }
    }
}

class Response : public QQuickImageResponse {
public:
    [[nodiscard]] QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(image);
    }
    [[nodiscard]] QString errorString() const override {
        return image.isNull() ? QStringLiteral("brak grafiki albo pliku nie da się odczytać") : QString();
    }
    void cancel() override { cancelled = true; }

    QImage image;
    std::atomic<bool> cancelled{false};
};

constexpr qsizetype kCacheKb = qsizetype{256} * 1024;

}  // namespace

EsImageProvider::EsImageProvider(std::filesystem::path dir, SvgAllowed svg_allowed)
    : dir_(std::move(dir)),
      svg_allowed_(svg_allowed ? std::move(svg_allowed) : [](const std::string& sha) {
          return std::ranges::contains(cli::app::system_logos(), sha, &cli::app::SystemLogo::sha256);
      }),
      cache_(kCacheKb) {
    pool_.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 2, 8));
}

QQuickImageResponse* EsImageProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    auto* const response = new Response;  // NOLINT(cppcoreguidelines-owning-memory): usuwa go silnik QML
    pool_.start([this, response, id, requestedSize] {
        if (!response->cancelled) {
            const QString key =
                QStringLiteral("%1 %2x%3").arg(id).arg(requestedSize.width()).arg(requestedSize.height());
            {
                const QMutexLocker lock(&cache_mu_);
                // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage): `cache_` to pole, nie wskaźnik
                if (const QImage* known = cache_.object(key)) {
                    response->image = *known;
                }
            }
            if (response->image.isNull()) {
                response->image = requestImage(id, nullptr, requestedSize);
                if (!response->image.isNull()) {
                    const QMutexLocker lock(&cache_mu_);
                    cache_.insert(key, new QImage(response->image), 1 + response->image.sizeInBytes() / 1024);
                }
            }
        }
        // Przez pętlę wątku odpowiedzi: sygnał wysłany stąd, zanim Qt się podłączy, przepada, a grafika nigdy
        // się nie pokazuje (qquickpixmapcache.cpp sprawdza flagę, którą ustawia dopiero ta pętla).
        QMetaObject::invokeMethod(response, &QQuickImageResponse::finished, Qt::QueuedConnection);
    });
    return response;
}

bool EsImageProvider::valid_id(const QString& id) {
    return id.size() == 64 && std::ranges::all_of(id, [](QChar c) {
               return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f');
           });
}

QImage EsImageProvider::requestImage(const QString& id, QSize* size, const QSize& requestedSize) {
    const QString file = id.section(u'/', 0, 0);
    const QString tint = id.section(u'/', 1);  // patrz `SystemLogo::tint`
    if (!valid_id(file)) {
        return {};
    }
    QImageReader reader(QString::fromStdWString((dir_ / file.toStdWString()).wstring()));
    QBuffer svg;
    if (reader.format().startsWith("svg")) {  // także spakowane „svgz”
        QFile source(reader.fileName());
        if (!source.open(QIODevice::ReadOnly)) {
            return {};
        }
        svg.setData(source.readAll());
        const auto sha = QCryptographicHash::hash(svg.data(), QCryptographicHash::Sha256).toHex();
        if (sha != file.toLatin1() || !svg_allowed_(sha.toStdString()) || !svg.open(QIODevice::ReadOnly)) {
            return {};
        }
        reader.setDevice(&svg);
    }
    reader.setAutoTransform(true);
    const QSize full = reader.size();
    if (size != nullptr) {
        *size = full;
    }
    // Jeden wymiar 0 (np. `sourceSize.width` bez wysokości) = drugi z proporcji; bez tego skala dawała 0×0 i
    // pusty obraz (5c-21).
    // Grafika wektorowa (logo platform) rysuje się od razu w docelowym rozmiarze, także większym od własnego.
    const bool vector = svg.isOpen();
    const int w = requestedSize.width();
    const int h = requestedSize.height();
    if (!full.isEmpty() && (w > 0 || h > 0)) {
        const QSize want(w > 0 ? w : full.width() * h / full.height(),
                         h > 0 ? h : full.height() * w / full.width());
        const QSize scaled = full.scaled(want, Qt::KeepAspectRatio);
        if (!scaled.isEmpty() && (vector || scaled.width() < full.width())) {
            reader.setScaledSize(scaled);
        }
    }
    QImage image = reader.read();
    if (tint == u"light") {
        lighten_greys(image);
    } else if (const QColor color(u'#' + tint); !tint.isEmpty() && color.isValid() && !image.isNull()) {
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&image);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(image.rect(), color);
    }
    return image;
}

}  // namespace es::ui
