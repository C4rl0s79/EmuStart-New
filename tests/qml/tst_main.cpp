// Testy QML (Qt Quick Test, offscreen): moduł EmuStart z przykładową biblioteką w AppState.
#include "es/ui/app_state.hpp"
#include "es/ui/image_provider.hpp"

#include <QFile>
#include <QImage>
#include <QQmlContext>
#include <QQmlEngine>
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>
#include <QtQuickTest/quicktest.h>

#include <string>
#include <vector>

Q_IMPORT_QML_PLUGIN(EmuStartPlugin)
Q_IMPORT_QML_PLUGIN(EsAdminPlugin)

namespace {

// 30 gier GOG, 12 Steam, 20 SNES, 8 PSX; tytuły „<Źródło> NN” sortują się po nazwie.
std::vector<es::api::LibraryItem> sample_library() {
    std::vector<es::api::LibraryItem> out;
    std::int64_t id = 1;
    const auto add = [&](const std::string& prefix, int n, es::api::GameSource source, const char* system) {
        for (int i = 1; i <= n; ++i) {
            es::api::LibraryItem g;
            g.id = "gog:" + std::to_string(id++);
            g.source = source;
            if (system != nullptr) {
                g.system_id = system;
            }
            g.title = prefix + (i < 10 ? " 0" : " ") + std::to_string(i);
            g.sort_title = g.title;
            g.year = 1990 + i;
            out.push_back(std::move(g));
        }
    };
    add("Gra GOG", 30, es::api::GameSource::gog, nullptr);
    add("Gra Steam", 12, es::api::GameSource::steam, nullptr);
    add("Gra SNES", 20, es::api::GameSource::emu, "snes");
    add("Gra PSX", 8, es::api::GameSource::emu, "psx");
    std::ranges::sort(out, {}, &es::api::LibraryItem::sort_title);
    return out;
}

}  // namespace

// Poza przestrzenią anonimową: Qt Quick Test woła slot przez QMetaObject po nazwie klasy.
class Setup : public QObject {
    Q_OBJECT
public:
    // Biblioteka jak bez serwera (tylko SNES) albo znowu pełna.
    Q_INVOKABLE void showLibrary(bool full) {
        auto games = sample_library();
        if (!full) {
            std::erase_if(games, [](const es::api::LibraryItem& g) { return g.system_id != "snes"; });
        }
        es::ui::AppState::instance()->setLibrary(std::move(games));
    }
public slots:
    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->rootContext()->setContextProperty(QStringLiteral("Samples"), this);
    }
    void applicationAvailable() {
        // `image://es/<id>` (R4-11): tylko 64 znaki [0-9a-f], nic, co wyjdzie poza katalog grafik.
        using es::ui::EsImageProvider;
        if (!EsImageProvider::valid_id(QString(64, u'a')) || EsImageProvider::valid_id(QString(64, u'A')) ||
            EsImageProvider::valid_id(QString(63, u'a')) ||
            EsImageProvider::valid_id(QStringLiteral("..") + QString(62, u'a')) ||
            EsImageProvider::valid_id(QString())) {
            qFatal("EsImageProvider::valid_id przepuszcza niepoprawny identyfikator");
        }
        // Sama szerokość dekodowania (tło hero, 5c-21): wysokość z proporcji, nie pusty obraz.
        {
            QTemporaryDir dir;
            const QString id(64, u'd');
            QImage(400, 200, QImage::Format_RGB32).save(dir.filePath(id), "PNG");
            EsImageProvider provider(dir.path().toStdWString());
            QSize full;
            const QImage img = provider.requestImage(id, &full, QSize(100, 0));
            if (full != QSize(400, 200) || img.size() != QSize(100, 50)) {
                qFatal("EsImageProvider: sama szerokość daje zły rozmiar");
            }
        }
        // Logo platformy (SVG) rysowane w rozmiarze ekranu, nie w swoim małym.
        {
            QTemporaryDir dir;
            const QString id(64, u'e');
            QFile svg(dir.filePath(id));
            if (!svg.open(QIODevice::WriteOnly) ||
                svg.write("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 40 20\"><path d=\"M0 "
                          "0h40v20H0z\"/></svg>") < 0) {
                qFatal("nie da się zapisać SVG");
            }
            svg.close();
            EsImageProvider provider(dir.path().toStdWString());
            if (provider.requestImage(id, nullptr, QSize(400, 400)).size() != QSize(400, 200)) {
                qFatal("EsImageProvider: SVG nie rośnie do żądanego rozmiaru");
            }
        }
        es::ui::AppState::instance()->setLibrary(sample_library());
        es::ui::AppState::instance()->sources()->setLogos({{QStringLiteral("sys:snes"), QString(64, u'e')}});
        // Tło i logo tylko dla pierwszej gry (gog:1): reszta bez grafik (5c-19).
        es::ui::AppState::instance()->library()->setArt({{"gog:1", std::string(64, 'b')}},
                                                        {{"gog:1", std::string(64, 'c')}});
    }
};

QUICK_TEST_MAIN_WITH_SETUP(es_qml_tests, Setup)

#include "tst_main.moc"
