#pragma once

// Przeglądarka grafik gry (7-6, ADR 0020): lista od dostawcy stronami, miniatury i duży podgląd. Każde
// otwarcie pyta dostawcę na nowo. Pliki z internetu czyta tylko `es-imgdec`; na ekran idą jego wyniki z
// katalogu podglądu. Własne wątki: długie dekodowanie animacji nie zatrzymuje poleceń gracza.

#include "es/cli/app/art_provider.hpp"
#include "es/cli/app/art_sync.hpp"

#include <QAbstractListModel>
#include <QString>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace es::ui {

class ArtBrowser : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool more READ more NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString gameId READ gameId NOTIFY changed)
    Q_PROPERTY(QString kind READ kind NOTIFY changed)  // cover, hero, logo
    Q_PROPERTY(bool animated READ animated NOTIFY changed)
    Q_PROPERTY(QVariantList games READ games NOTIFY changed)  // {id, title} do wyboru
    Q_PROPERTY(QString picked READ picked NOTIFY changed)
    Q_PROPERTY(QString pickedTitle READ pickedTitle NOTIFY changed)      // pusty = serwis sam rozpoznał grę
    Q_PROPERTY(QVariantList sources READ sources NOTIFY sourcesChanged)  // {id, label}: serwisy z kluczem
    Q_PROPERTY(QString source READ source NOTIFY changed)
    // Duży podgląd: pusty adres = jeszcze się wczytuje albo `previewFailed`.
    Q_PROPERTY(QUrl preview READ preview NOTIFY previewChanged)
    Q_PROPERTY(bool previewFailed READ previewFailed NOTIFY previewChanged)

public:
    struct Backend {
        std::vector<cli::app::ArtProviderClient> providers;  // brak = nie ma żadnego klucza
        cli::app::ArtSend download;
        cli::app::ArtSync::Decode decode;
        std::filesystem::path dir;                    // katalog podglądu
        std::function<void(const std::string&)> log;  // przyczyna nieudanej grafiki
    };
    explicit ArtBrowser(QObject* parent = nullptr);
    ~ArtBrowser() override;
    ArtBrowser(const ArtBrowser&) = delete;
    ArtBrowser& operator=(const ArtBrowser&) = delete;
    ArtBrowser(ArtBrowser&&) = delete;
    ArtBrowser& operator=(ArtBrowser&&) = delete;

    // Wołane przy każdym otwarciu, więc widzi klucz dodany w Ustawieniach.
    void setBackend(std::function<Backend()> make) { make_ = std::move(make); }
    // Dostawca i dekoder programu dla `<root>`.
    static Backend program(const std::filesystem::path& root, const std::filesystem::path& keys);

    enum Role { FileRole = Qt::UserRole + 1, FailedRole, InfoRole };
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const { return static_cast<int>(items_.size()); }
    [[nodiscard]] bool busy() const { return searching_ || std::ranges::any_of(feeds_, &Feed::busy); }
    [[nodiscard]] bool more() const { return std::ranges::any_of(feeds_, &Feed::more); }
    [[nodiscard]] QString message() const { return message_; }
    [[nodiscard]] QString gameId() const { return game_id_; }
    [[nodiscard]] QString kind() const;
    [[nodiscard]] bool animated() const noexcept { return animated_; }
    [[nodiscard]] QVariantList games() const { return games_; }
    [[nodiscard]] QString picked() const;
    [[nodiscard]] QString pickedTitle() const;
    [[nodiscard]] QVariantList sources() const;
    [[nodiscard]] QString source() const;
    [[nodiscard]] QUrl preview() const { return preview_; }
    [[nodiscard]] bool previewFailed() const noexcept { return preview_failed_; }

    Q_INVOKABLE void open(const QString& gameId, const QString& title, int year);
    Q_INVOKABLE void close();
    Q_INVOKABLE void useSource(const QString& id);
    Q_INVOKABLE void show(const QString& kind, bool animated);
    // Tytuły do wyboru; `show` = od razu grafiki najbliższego.
    Q_INVOKABLE void search(const QString& title, bool show = false) { find(title, show, false); }
    Q_INVOKABLE void choose(const QString& id);  // gracz wskazał grę: zapamiętana
    void remember(api::ArtProvider provider);    // pokazana gra jest właściwa
    void setMatches(cli::app::ArtSync::Matches matches) { matches_ = std::move(matches); }
    [[nodiscard]] std::optional<api::ArtProvider> providerOf(const QString& ref) const;
    Q_INVOKABLE void loadMore();
    // Miniatura widocznego kafelka; animacja bez miniatury wczytuje się cała, po jednej.
    Q_INVOKABLE void loadThumb(int row);
    Q_INVOKABLE void openPreview(int row);
    Q_INVOKABLE [[nodiscard]] QString refAt(int row) const;
    Q_INVOKABLE [[nodiscard]] QString infoAt(int row) const;

signals:
    void countChanged();
    void sourcesChanged();  // osobno: nowa lista tworzy przyciski od nowa i zabiera im fokus
    void changed();
    void previewChanged();
    void matched(const es::cli::app::ArtSync::Matches& changed);  // pusty numer = zapomnij

private:
    struct Item {
        api::ArtProvider provider;
        cli::app::ArtItem art;
        QUrl thumb;
        bool asked = false;
        bool failed = false;
    };
    struct Feed {  // jeden serwis na liście
        api::ArtProvider provider;
        int page = -1;  // ostatnia wczytana
        bool more = false;
        bool busy = false;
    };
    struct Kept {
        std::vector<Item> items;
        std::vector<Feed> feeds;
    };
    struct Title {  // tytuł do wyboru, złożony z wpisów serwisów
        std::string name;
        std::optional<int> year;
        std::map<api::ArtProvider, std::string> ids;
    };
    template <class Work, class Done>
    void run(QThreadPool& pool, const std::shared_ptr<std::atomic<int>>& current, Work work, Done done);
    // Serwisy na liście; bez `any` tylko te, które mają pokazywany rodzaj.
    [[nodiscard]] std::vector<const cli::app::ArtProviderClient*> active(bool any = false) const;
    [[nodiscard]] const cli::app::ArtProviderClient& client(api::ArtProvider provider) const;
    [[nodiscard]] Feed& feed(api::ArtProvider provider);
    void start(api::ArtProvider provider);  // rozpoznaje grę w serwisie i bierze pierwszą stronę
    void find(const QString& title, bool show, bool automatic);
    void settle();   // jeden z serwisów skończył
    void restart();  // unieważnia trwające zapytania i czyści listę
    void keep();
    void load();
    void fetchPage(api::ArtProvider provider, int page);
    void failed(api::ArtProvider provider, const cli::app::ArtFail& f);
    void addTitles(api::ArtProvider provider, const std::vector<cli::app::ArtCandidate>& found);
    void showNearest(const cli::app::ArtGame& game);

    std::function<Backend()> make_;
    std::shared_ptr<const Backend> backend_;
    std::optional<api::ArtProvider> only_;  // brak = wszystkie serwisy naraz
    std::vector<Feed> feeds_;
    std::vector<Title> titles_;
    bool searching_ = false;  // szukanie, po którym od razu będą grafiki
    int pending_ = 0;         // serwisy, które jeszcze nie podały tytułów
    std::vector<Item> items_;
    std::map<std::tuple<std::optional<api::ArtProvider>, api::MediaKind, bool>, Kept> kept_;
    // Gra pokazana w serwisie: pusty numer = serwis jej nie ma, pusty tytuł = rozpoznał ją sam.
    std::map<api::ArtProvider, cli::app::ArtSync::Match> picks_;
    cli::app::ArtSync::Matches matches_;
    QString game_id_;
    cli::app::ArtGame game_;  // o tę grę pytane są serwisy
    QString message_;
    QVariantList games_;
    api::MediaKind kind_ = api::MediaKind::cover;
    bool animated_ = false;
    QUrl preview_;
    bool preview_failed_ = false;
    std::shared_ptr<std::atomic<int>> list_ = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<int>> names_ = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<int>> shown_ = std::make_shared<std::atomic<int>>(0);
    QThreadPool asks_;   // zapytania: serwisy odpowiadają niezależnie
    QThreadPool pool_;   // miniatury
    QThreadPool heavy_;  // animacje: po jednej, dekodowanie zajmuje rdzeń i pamięć
    QThreadPool full_;   // duży podgląd nie czeka za miniaturami
};

// Nazwa pliku grafiki w `Backend::dir`.
[[nodiscard]] std::filesystem::path art_file(const ArtBrowser::Backend& b, api::ArtProvider provider,
                                             const std::string& ref, bool animated, int side);
// Plik dostawcy po `es-imgdec`; pusta ścieżka = nie da się pobrać albo odczytać, albo `stale` (gracz ogląda
// już co innego).
[[nodiscard]] std::filesystem::path fetch_art(const ArtBrowser::Backend& b, api::ArtProvider provider,
                                              const std::string& ref, bool animated, int side,
                                              const std::function<bool()>& stale);

}  // namespace es::ui
