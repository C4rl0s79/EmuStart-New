#include "es/ui/image_provider.hpp"

#include <QImageReader>

#include <algorithm>
#include <utility>

namespace es::ui {

EsImageProvider::EsImageProvider(std::filesystem::path dir)
    : QQuickImageProvider(QQuickImageProvider::Image), dir_(std::move(dir)) {}

bool EsImageProvider::valid_id(const QString& id) {
    return id.size() == 64 && std::ranges::all_of(id, [](QChar c) {
               return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f');
           });
}

QImage EsImageProvider::requestImage(const QString& id, QSize* size, const QSize& requestedSize) {
    if (!valid_id(id)) {
        return {};
    }
    QImageReader reader(QString::fromStdWString((dir_ / id.toStdWString()).wstring()));
    reader.setAutoTransform(true);
    const QSize full = reader.size();
    if (size != nullptr) {
        *size = full;
    }
    // Jeden wymiar 0 (np. `sourceSize.width` bez wysokości) = drugi z proporcji; bez tego skala dawała 0×0 i
    // pusty obraz (5c-21).
    // Grafika wektorowa (logo platform) rysuje się od razu w docelowym rozmiarze, także większym od własnego.
    const bool vector = reader.format() == "svg";
    if (full.isValid() && requestedSize.width() > 0 && (vector || full.width() > requestedSize.width())) {
        const QSize want(requestedSize.width(), requestedSize.height() > 0
                                                    ? requestedSize.height()
                                                    : full.height() * requestedSize.width() / full.width());
        reader.setScaledSize(full.scaled(want, Qt::KeepAspectRatio));
    }
    return reader.read();
}

}  // namespace es::ui
