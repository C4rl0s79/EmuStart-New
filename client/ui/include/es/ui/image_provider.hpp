#pragma once

// `image://es/<sha256>` (R4-11): tylko 64 znaki hex, plik `<dir>/<sha256>` z lokalnej kopii grafik
// (MediaSync). Bez bazy, więc działa z wielu wątków naraz; skalowanie do `sourceSize` przy dekodowaniu.

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>
#include <QThreadPool>

#include <filesystem>
#include <functional>
#include <string>

namespace es::ui {

class EsImageProvider : public QQuickAsyncImageProvider {
public:
    // SVG rysuje proces okna, więc tylko pliki o skrócie z listy; domyślnie logo platform wpisane w program.
    using SvgAllowed = std::function<bool(const std::string& sha256)>;
    explicit EsImageProvider(std::filesystem::path dir, SvgAllowed svg_allowed = {});

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    void wait() { pool_.waitForDone(); }  // do testów
    // Odczyt z pliku w wątku wołającego (bezpieczny dla wielu wątków).
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

    // Identyfikator grafiki: dokładnie 64 znaki [0-9a-f].
    [[nodiscard]] static bool valid_id(const QString& id);

private:
    std::filesystem::path dir_;
    SvgAllowed svg_allowed_;
    QMutex cache_mu_;
    QCache<QString, QImage> cache_;  // koszt w KB; plik o danym skrócie się nie zmienia
    QThreadPool pool_;               // ostatni: czeka na zadania, zanim zniknie reszta
};

}  // namespace es::ui
