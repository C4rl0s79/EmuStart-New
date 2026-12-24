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
    Q_PROPERTY(QVariantList games READ games NOTIFY changed)      // {id, title} do wyboru
    Q_PROPERTY(QString picked READ picked NOTIFY changed)
    Q_PROPERTY(QString pickedTitle READ pickedTitle NOTIFY changed)  // pusty = serwis sam rozpoznał grę
    Q_PROPERTY(QVariantList sources READ sources NOTIFY changed)  // {id, label}: serwisy z kluczem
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
    static Backend program(const std::filesystem::path& root);

    enum Role { FileRole = Qt::UserRole + 1, FailedRole, InfoRole };
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const { return static_cast<int>(items_.size()); }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] bool more() const noexcept { return more_; }
    [[nodiscard]] QString message() const { return message_; }
    [[nodiscard]] QString gameId() const { return game_id_; }
    [[nodiscard]] QString kind() const;
    [[nodiscard]] bool animated() const noexcept { return animated_; }
    [[nodiscard]] QVariantList games() const { return games_; }
    [[nodiscard]] QString picked() const { return picked_; }
    [[nodiscard]] QString pickedTitle() const { return picked_title_; }
    [[nodiscard]] QVariantList sources() const;
    [[nodiscard]] QString source() const;
    [[nodiscard]] QUrl preview() const { return preview_; }
    [[nodiscard]] bool previewFailed() const noexcept { return preview_failed_; }

    Q_INVOKABLE void open(const QString& gameId, const QString& title, int year);
    Q_INVOKABLE void close();
    Q_INVOKABLE void useSource(const QString& id);
    Q_INVOKABLE void show(const QString& kind, bool animated);
    // Tytuły do wyboru; `show` = od razu grafiki najbliższego.
    Q_INVOKABLE void search(const QString& title, bool show = false);
    Q_INVOKABLE void pick(const QString& id);
    Q_INVOKABLE void choose(const QString& id);  // gracz wskazał grę: zapamiętana
    void remember();                             // pokazana gra jest właściwa
    void setMatches(cli::app::ArtSync::Matches matches) { matches_ = std::move(matches); }
    Q_INVOKABLE void loadMore();
    // Miniatura widocznego kafelka; animacja bez miniatury wczytuje się cała, po jednej.
    Q_INVOKABLE void loadThumb(int row);
    Q_INVOKABLE void openPreview(int row);
    Q_INVOKABLE [[nodiscard]] QString refAt(int row) const;
    Q_INVOKABLE [[nodiscard]] QString infoAt(int row) const;
    [[nodiscard]] api::ArtProvider provider() const noexcept { return provider_; }

signals:
    void countChanged();
    void changed();
    void previewChanged();
    void matched(const QString& gameId, const QString& provider, const QString& id, const QString& title);

private:
    struct Item {
        cli::app::ArtItem art;
        QUrl thumb;
        bool asked = false;
        bool failed = false;
    };
    struct Kept {
        std::vector<Item> items;
        int page = 0;
        bool more = false;
    };
    template <class Work, class Done>
    void run(QThreadPool& pool, const std::shared_ptr<std::atomic<int>>& current, Work work, Done done);
    [[nodiscard]] const cli::app::ArtProviderClient* client() const;
    void identify();
    void restart();  // unieważnia trwające zapytania i czyści listę
    void keep();
    void load();
    void fetchPage(int page);
    void failed(const cli::app::ArtFail& f);
    void setGames(const std::vector<cli::app::ArtCandidate>& found, bool show);

    std::function<Backend()> make_;
    std::shared_ptr<const Backend> backend_;
    api::ArtProvider provider_ = api::ArtProvider::steamgriddb;
    std::vector<Item> items_;
    std::map<std::tuple<api::ArtProvider, QString, api::MediaKind, bool>, Kept> kept_;
    std::map<api::ArtProvider, std::pair<QString, QString>> picks_;  // gra pokazana w serwisie: numer, tytuł
    cli::app::ArtSync::Matches matches_;
    QString game_id_;
    cli::app::ArtGame game_;
    QString message_;
    QVariantList games_;
    QString picked_;
    QString picked_title_;
    api::MediaKind kind_ = api::MediaKind::cover;
    bool animated_ = false;
    bool busy_ = false;
    bool more_ = false;
    int page_ = 0;
    QUrl preview_;
    bool preview_failed_ = false;
    std::shared_ptr<std::atomic<int>> list_ = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<int>> names_ = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<int>> shown_ = std::make_shared<std::atomic<int>>(0);
    QThreadPool pool_;   // zapytania i miniatury
    QThreadPool heavy_;  // animacje: po jednej, dekodowanie zajmuje rdzeń i pamięć
    QThreadPool full_;   // duży podgląd i tytuły nie czekają za miniaturami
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
