#pragma once

// `image://es/<sha256>` (R4-11): tylko 64 znaki hex, plik `<dir>/<sha256>` z lokalnej kopii grafik
// (MediaSync). Bez bazy, więc działa z wątku ładowania obrazów; skalowanie do `sourceSize` przy dekodowaniu.

#include <QQuickImageProvider>

#include <filesystem>
#include <functional>
#include <string>

namespace es::ui {

class EsImageProvider : public QQuickImageProvider {
public:
    // SVG rysuje proces okna, więc tylko pliki o skrócie z listy; domyślnie logo platform wpisane w program.
    using SvgAllowed = std::function<bool(const std::string& sha256)>;
    explicit EsImageProvider(std::filesystem::path dir, SvgAllowed svg_allowed = {});

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

    // Identyfikator grafiki: dokładnie 64 znaki [0-9a-f].
    [[nodiscard]] static bool valid_id(const QString& id);

private:
    std::filesystem::path dir_;
    SvgAllowed svg_allowed_;
};

}  // namespace es::ui
