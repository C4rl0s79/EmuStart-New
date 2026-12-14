#pragma once

// `image://es/<sha256>` (R4-11): tylko 64 znaki hex, plik `<dir>/<sha256>` z lokalnej kopii grafik
// (MediaSync). Bez bazy, więc działa z wątku ładowania obrazów; skalowanie do `sourceSize` przy dekodowaniu.

#include <QQuickImageProvider>

#include <filesystem>

namespace es::ui {

class EsImageProvider : public QQuickImageProvider {
public:
    explicit EsImageProvider(std::filesystem::path dir);

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

    // Identyfikator grafiki: dokładnie 64 znaki [0-9a-f].
    [[nodiscard]] static bool valid_id(const QString& id);

private:
    std::filesystem::path dir_;
};

}  // namespace es::ui
