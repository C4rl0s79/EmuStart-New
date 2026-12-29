// Testy QML (Qt Quick Test, offscreen): moduł EmuStart z przykładową biblioteką w AppState.
#include "es/ui/app_state.hpp"
#include "es/ui/image_provider.hpp"

#include <QBuffer>
#include <QCryptographicHash>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>
#include <QtQuickTest/quicktest.h>

#include <atomic>
#include <memory>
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
            if (system != nullptr && prefix == "Gra SNES") {  // 6b-20: filtry i ukrywanie
                g.genres = i % 2 == 0 ? std::vector<std::string>{"Platform"}
                                      : std::vector<std::string>{"Action", "Puzzle"};
                g.players = i <= 5 ? 4 : 1;
                g.developer = i <= 3 ? "Capcom" : "Konami";  // 8-32
                g.regions =
                    i % 2 == 0 ? std::vector<std::string>{"Japan", "USA"} : std::vector<std::string>{"Japan"};
                g.size = 1000 + i;
                if (i == 20) {
                    g.flags = {es::api::GameFlag::demo};
                }
            } else if (prefix == "Gra GOG" && i == 1) {
                g.genres = {"Platformer"};
            }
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

// Dostawca bez sieci: 50 grafik na pierwszej stronie, 11 na drugiej (jedna powtórzona). Animacja to GIF 2×1
// z dwiema klatkami po 100 ms, statyczna to PNG.
es::ui::ArtBrowser::Backend fake_art(const std::filesystem::path& dir) {
    namespace app = es::cli::app;
    es::ui::ArtBrowser::Backend b;
    b.dir = dir;
    app::ArtProviderClient p;
    p.animated = true;
    p.identify = [](const app::ArtGame& g) -> std::expected<std::optional<std::string>, app::ArtFail> {
        if (g.title == "Przerwa") {
            return std::unexpected(app::ArtFail{app::ArtFail::Why::limited, std::chrono::seconds(60)});
        }
        return g.title == "Nieznana" ? std::nullopt : std::optional<std::string>("1");
    };
    p.search = [](const app::ArtGame& game) -> std::expected<std::vector<app::ArtCandidate>, app::ArtFail> {
        if (game.title == "awaria") {
            return std::unexpected(app::ArtFail{});
        }
        if (game.title == "Przerwa") {  // 8-82: inny powód niż w rozpoznaniu zdradza drugie pytanie
            return std::unexpected(app::ArtFail{app::ArtFail::Why::rejected});
        }
        return std::vector<app::ArtCandidate>{{"1", "Gra A", 1990}, {"2", "Gra B", {}}};
    };
    p.art = [](const std::string& id, const app::ArtAsk& ask) -> std::expected<app::ArtPage, app::ArtFail> {
        app::ArtPage page;
        for (int i = ask.page * 49; i < (ask.kind == es::api::MediaKind::logo ? 1
                                         : ask.page == 0                      ? 50
                                                                              : 60);
             ++i) {
            page.items.push_back({.ref = id + "/" + std::to_string(i) + ".png",
                                  .thumb = ask.animated && i == 0 ? "1/0-mini.png" : "",
                                  .w = 600,
                                  .h = 900,
                                  .author = "Ola"});
        }
        page.more = ask.page == 0;
        return page;
    };
    b.providers.push_back(p);
    p.provider = es::api::ArtProvider::igdb;  // drugi serwis: jedna strona, inne numery, bez logo i animacji
    p.animated = false;
    p.kinds = {es::api::MediaKind::cover, es::api::MediaKind::hero};
    p.identify = [](const app::ArtGame& g) -> std::expected<std::optional<std::string>, app::ArtFail> {
        return g.title == "Przerwa" ? std::nullopt : std::optional<std::string>("9");
    };
    p.search = [other = p.search](
                   const app::ArtGame& g) -> std::expected<std::vector<app::ArtCandidate>, app::ArtFail> {
        return g.title == "Przerwa" ? std::vector<app::ArtCandidate>{{"7", "Przerwa na kawę", 1990}}
                                    : other(g);
    };
    p.art = [](const std::string& id, const app::ArtAsk&) -> std::expected<app::ArtPage, app::ArtFail> {
        return app::ArtPage{
            {{.ref = "t_1080p/" + id + ".jpg", .thumb = {}, .w = 1920, .h = 1080, .author = {}}}, false};
    };
    b.providers.push_back(p);
    b.download = [](const es::net::PublicRequest&) -> es::net::NetResult<es::net::Response> {
        es::net::Response res;
        res.result(200);
        res.body() = "x";
        return res;
    };
    b.decode = [](std::span<const std::uint8_t>,
                  const es::imgdec::DecodeRequest& d) -> es::imgdec::MediaResult<es::imgdec::ReencodedImage> {
        QByteArray bytes;
        if (d.animated) {
            const QByteArray frame = QByteArray::fromHex("21f904000a0000002c000000000200010000");
            bytes = QByteArray::fromHex("47494638396102000100800000ff00000000ff") +
                    QByteArray::fromHex("21ff0b4e45545343415045322e300301000000") + frame +
                    QByteArray::fromHex(
                        "02028400"
                        "00") +
                    frame +
                    QByteArray::fromHex(
                        "02028c0a"
                        "00") +
                    QByteArray::fromHex("3b");
        } else {
            QBuffer out(&bytes);
            QImage img(60, 90, QImage::Format_RGB32);
            img.fill(QColor(200, 90, 40));
            img.save(&out, "PNG");
        }
        es::imgdec::ReencodedImage img;
        img.variants.push_back({es::api::MediaVariant::orig, {bytes.begin(), bytes.end()}});
        return img;
    };
    return b;
}

}  // namespace

// Poza przestrzenią anonimową: Qt Quick Test woła slot przez QMetaObject po nazwie klasy.
class Setup : public QObject {
    Q_OBJECT
public:
    // 7-12: animacje z dostawcy bez sieci. Wybrane okładki gog:1 i gog:2; `ownHero` = ręczne tło statyczne
    // gog:1.
    Q_INVOKABLE void takeGame(const QVariantMap& game) { es::ui::AppState::instance()->takeGame(game); }
    Q_INVOKABLE void failGame(const QString& id, const QString& message) {
        es::ui::AppState::instance()->failGame(id, message);
    }
    Q_INVOKABLE void clearMessage() { es::ui::AppState::instance()->setJobFinished(true, {}); }
    Q_INVOKABLE void motion(bool on, bool ownHero = false) {
        using es::api::ArtProvider;
        using es::api::MediaKind;
        auto* m = es::ui::AppState::instance()->motion();
        m->setLimit(std::uintmax_t{2} << 30U);
        if (!on) {
            m->setChoices({});
            m->setBackend({});
            return;
        }
        std::vector<es::cli::app::ArtSync::Own> own{
            {"gog:1", MediaKind::cover, ArtProvider::steamgriddb, "1/1.png", true},
            {"gog:2", MediaKind::cover, ArtProvider::steamgriddb, "1/2.png", true}};
        if (ownHero) {
            own.push_back({"gog:1", MediaKind::hero, ArtProvider::steamgriddb, "1/3.png", false});
        }
        m->setBackend(
            [this] { return fake_art(std::filesystem::path(art_dir_.path().toStdWString()) / "ruch"); });
        m->setChoices(own);
    }
    // Serwis prosi o przerwę przy pierwszym pytaniu; `motionAsked` = ile razy go zapytano.
    Q_INVOKABLE void motionRefused() {
        auto* m = es::ui::AppState::instance()->motion();
        m->setChoices({});
        m->setBackend([this] {
            auto b = fake_art(std::filesystem::path(art_dir_.path().toStdWString()) / "ruch-odmowa");
            b.providers.resize(1);
            b.providers.front().identify = [this](const es::cli::app::ArtGame&)
                -> std::expected<std::optional<std::string>, es::cli::app::ArtFail> {
                ++asked_;
                return std::unexpected(es::cli::app::ArtFail{es::cli::app::ArtFail::Why::limited});
            };
            return b;
        });
    }
    Q_INVOKABLE int motionAsked() const { return asked_; }
    // Pobieranie czeka na `motionRelease`; `motionDecoded` = ile plików poszło potem do dekodowania.
    Q_INVOKABLE void motionSlow() {
        motion(true);
        released_ = false;
        es::ui::AppState::instance()->motion()->setBackend([this] {
            auto b = fake_art(std::filesystem::path(art_dir_.path().toStdWString()) / "ruch-wolno");
            b.download = [this, get = b.download](const es::net::PublicRequest& q) {
                ++downloading_;
                released_.wait(false);
                return get(q);
            };
            b.decode = [this, decode = b.decode](std::span<const std::uint8_t> bytes,
                                                 const es::imgdec::DecodeRequest& d) {
                ++decoded_;
                return decode(bytes, d);
            };
            return b;
        });
    }
    Q_INVOKABLE int motionDownloading() const { return downloading_; }
    Q_INVOKABLE int motionDecoded() const { return decoded_; }
    Q_INVOKABLE void motionRelease() {
        released_ = true;
        released_.notify_all();
    }
    Q_INVOKABLE void motionActive(bool active) { es::ui::AppState::instance()->motion()->setActive(active); }
    // Limit dysku 1 bajt: po przygotowaniu zostaje tylko najnowszy plik.
    Q_INVOKABLE void motionLimit() { es::ui::AppState::instance()->motion()->setLimit(1); }
    Q_INVOKABLE int motionFiles() const {
        return static_cast<int>(
            QDir(art_dir_.path() + QStringLiteral("/ruch")).entryList({QStringLiteral("*.webp")}).size());
    }
    // Biblioteka jak bez serwera (tylko SNES) albo znowu pełna.
    Q_INVOKABLE void showLibrary(bool full) {
        auto games = sample_library();
        const auto whole = games;
        if (!full) {
            std::erase_if(games, [](const es::api::LibraryItem& g) { return g.system_id != "snes"; });
        }
        es::ui::AppState::instance()->setLibrary(std::move(games), full ? nullptr : &whole);
    }
    // Praca w tle: nowa okładka (te same gry) albo też `more` nowych gier na początku listy.
    Q_INVOKABLE void refreshLibrary(int more) {
        auto games = sample_library();
        games.back().cover_sha256 = std::string(64, 'a');
        for (int i = 0; i < more; ++i) {
            es::api::LibraryItem g = games.front();
            g.id = "gog:nowa" + std::to_string(i);
            g.title = g.sort_title = "AAA " + std::to_string(i);
            games.insert(games.begin(), g);
        }
        es::ui::AppState::instance()->setLibrary(std::move(games), nullptr);
    }
    // Marki „Kraina” i „Saga” z dwiema wspólnymi seriami (30 gier GOG po połowie), osobna seria SNES,
    // kolekcja; `favorites`: też „ulubione”.
    Q_INVOKABLE void showGroups(bool on, bool favorites = false) {
        using Names = std::vector<std::string>;
        auto groups = std::make_shared<es::ui::LibraryGroups>();
        for (const es::api::LibraryItem& g : on ? sample_library() : std::vector<es::api::LibraryItem>()) {
            const int n = std::stoi(g.title.substr(g.title.size() - 2));
            if (g.source == es::api::GameSource::gog) {
                groups->series.push_back({g.id,
                                          Names{n <= 15 ? "Kraina Saga Lasu" : "Kraina Saga Morza"},
                                          {"Kraina", "Saga"},
                                          1'000'000 - n,
                                          false});
            } else if (g.system_id == "snes" && n <= 3) {
                groups->series.push_back({g.id, Names{"Gra SNES"}, {}, 0, false});
            }
            if (n == 1) {
                groups->collections.push_back({"Na wieczór", g.id, true});
                if (favorites) {
                    groups->collections.push_back({"ulubione", g.id, true});
                }
            }
        }
        es::ui::AppState::instance()->setGroups(std::move(groups));
    }
    // Zrzut do obejrzenia: tylko gdy ustawiono ES_QML_SHOTS.
    // 8-87: czy kursor myszy jest schowany.
    Q_INVOKABLE bool pointerHidden() const {
        const QCursor* c = QGuiApplication::overrideCursor();
        return c != nullptr && c->shape() == Qt::BlankCursor;
    }
    Q_INVOKABLE QString shotDir() const { return qEnvironmentVariable("ES_QML_SHOTS"); }
    // 8-41: wybór DLC tak, jak dostaje go wątek poleceń. Lista z ekranu przychodzi jako żywy QJSValue.
    Q_INVOKABLE QString chosenDlcs(const QVariant& dlcs) const {
        const auto list = es::ui::AppState::chosenDlcs(dlcs);
        return list ? u'[' + list->join(u',') + u']' : QStringLiteral("wszystkie");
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
            if (provider.requestImage(id, nullptr, QSize(0, 50)).size() != QSize(100, 50) ||
                provider.requestImage(id, nullptr, QSize(0, 900)).size() != QSize(400, 200)) {
                qFatal("EsImageProvider: sama wysokość daje zły rozmiar");
            }
        }
        // 8-120: wiele grafik naraz, każda właściwa; druga prośba z pamięci, bez pliku; brak pliku = błąd.
        {
            QTemporaryDir dir;
            const auto id = [](int i) { return QString::number(i, 16).rightJustified(64, u'0'); };
            for (int i = 0; i < 60; ++i) {
                QImage picture(40, 60, QImage::Format_RGB32);
                picture.fill(QColor(i * 4, 0, 0));
                picture.save(dir.filePath(id(i)), "PNG");
            }
            EsImageProvider provider(dir.path().toStdWString());
            const auto load = [&](int from, int count) {
                std::vector<std::unique_ptr<QQuickImageResponse>> all;
                for (int i = from; i < from + count; ++i) {
                    all.emplace_back(provider.requestImageResponse(id(i), QSize(20, 0)));
                }
                provider.wait();
                return all;
            };
            for (int round = 0; round < 2; ++round) {
                const auto all = load(0, 60);
                for (int i = 0; i < 60; ++i) {
                    const std::unique_ptr<QQuickTextureFactory> texture(
                        all[static_cast<std::size_t>(i)]->textureFactory());
                    const QImage image = texture ? texture->image() : QImage();
                    if (image.size() != QSize(20, 30) || image.pixelColor(10, 10) != QColor(i * 4, 0, 0)) {
                        qFatal("EsImageProvider: grafiki wczytane naraz są pomylone albo puste");
                    }
                    QFile::remove(dir.filePath(id(i)));
                }
            }
            if (load(999, 1).front()->errorString().isEmpty()) {
                qFatal("EsImageProvider: brak pliku bez błędu");
            }
        }

        // Logo platformy (SVG) rysowane w rozmiarze ekranu, nie w swoim małym.
        {
            QTemporaryDir dir;
            const QByteArray body =
                "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 40 20\"><path d=\"M0 "
                "0h40v20H0z\"/></svg>";
            const QString id = QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex();
            const QString fake(64, u'e');
            for (const QString& name : {id, fake}) {
                QFile svg(dir.filePath(name));
                if (!svg.open(QIODevice::WriteOnly) || svg.write(body) < 0) {
                    qFatal("nie da się zapisać SVG");
                }
            }
            EsImageProvider provider(dir.path().toStdWString(), [](const std::string&) { return true; });
            EsImageProvider strict(dir.path().toStdWString());
            if (!strict.requestImage(id, nullptr, {}).isNull() ||
                !provider.requestImage(fake, nullptr, {}).isNull()) {
                qFatal("EsImageProvider rysuje SVG spoza listy logo albo pod cudzym skrótem");
            }
            if (provider.requestImage(id + "/ff0000", nullptr, QSize(40, 20)).pixelColor(20, 10) !=
                    QColor(255, 0, 0) ||
                provider.requestImage(id + "/light", nullptr, QSize(40, 20)).pixelColor(20, 10).value() <
                    200) {
                qFatal("EsImageProvider: zły kolor logo");
            }
            if (provider.requestImage(id, nullptr, QSize(400, 400)).size() != QSize(400, 200)) {
                qFatal("EsImageProvider: SVG nie rośnie do żądanego rozmiaru");
            }
        }
        es::ui::AppState::instance()->art()->setBackend(
            [this] { return fake_art(art_dir_.path().toStdWString()); });
        es::ui::AppState::instance()->setLibrary(sample_library());
        es::ui::AppState::instance()->sources()->setLogos({{QStringLiteral("sys:snes"), QString(64, u'e')},
                                                           {QStringLiteral("src:gog"), QString(64, u'd')}});
        // Tło i logo tylko dla pierwszej gry (gog:1): reszta bez grafik (5c-19).
        es::ui::AppState::instance()->library()->setArt({{"gog:1", std::string(64, 'b')}},
                                                        {{"gog:1", std::string(64, 'c')}});
    }

private:
    QTemporaryDir art_dir_;
    std::atomic<int> asked_{0};
    std::atomic<int> downloading_{0};
    std::atomic<int> decoded_{0};
    std::atomic<bool> released_{true};
};

QUICK_TEST_MAIN_WITH_SETUP(es_qml_tests, Setup)

#include "tst_main.moc"
