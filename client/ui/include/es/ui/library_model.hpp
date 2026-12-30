#pragma once

// Modele biblioteki dla QML (SPECIFICATION §11–12): jedna lista gier w pamięci, filtr i wyszukiwanie na
// indeksach (bez kopiowania wierszy), panel źródeł i systemów z liczbą gier. Ten sam model dla pulpitu i TV.

#include "es/api/dto.hpp"
#include "es/ui/group_tree.hpp"

#include <QAbstractListModel>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace es::ui {

// „The Seria: Podtytuł” → „seria podtytuł”: wspólny klucz tytułów gier, nazw serii i nazw plików ilustracji.
[[nodiscard]] QString title_words(const std::string& title);

class LibraryModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("dostępny przez AppState.library")
    // "" = wszystkie; "src:gog", "src:steam"; "sys:<system_id>"; "grp:series", "grp:collections" (7-7b);
    // "fam:pc", "fam:console", "fam:computer", "fam:arcade" (8-21); "fav:" = ulubione.
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // Wszystkie znane gry, także ukryte i odfiltrowane; 0 = nie ma czego pokazać.
    Q_PROPERTY(int games READ games NOTIFY gamesChanged)
    // Filtry gracza (6b-20): klucze z `facet()`, "" = bez filtra. `activeFilters` = ile z nich jest
    // ustawionych.
    Q_PROPERTY(QString genre READ genre WRITE setGenre NOTIFY filtersChanged)
    Q_PROPERTY(QString decade READ decade WRITE setDecade NOTIFY filtersChanged)
    Q_PROPERTY(QString players READ players WRITE setPlayers NOTIFY filtersChanged)
    Q_PROPERTY(QString region READ region WRITE setRegion NOTIFY filtersChanged)
    Q_PROPERTY(QString developer READ developer WRITE setDeveloper NOTIFY filtersChanged)
    Q_PROPERTY(QString platform READ platform WRITE setPlatform NOTIFY filtersChanged)
    Q_PROPERTY(int activeFilters READ activeFilters NOTIFY filtersChanged)
    // Otwarta seria albo kolekcja ze wszystkimi poziomami („Świat › Seria”); "" = nie w grupie.
    Q_PROPERTY(QString crumbs READ crumbs NOTIFY crumbsChanged)

public:
    enum Role {
        GameIdRole = Qt::UserRole + 1,
        TitleRole,
        SystemRole,
        SourceRole,
        YearRole,
        CoverRole,
        HeroRole,
        LogoRole,
        GroupRole,         // kafel serii albo kolekcji; false = gra
        PlatformLogoRole,  // adres logo platformy gry; pusty = nie ma logo
        StatusRole,        // „ready” = zainstalowana, „paused” = wstrzymana instalacja, pusty = do pobrania
        WideRole           // kafel serii (8-6): poziomy 20:9 z ilustracją i logo
    };

    explicit LibraryModel(QObject* parent = nullptr);

    void setItems(std::vector<api::LibraryItem> items);
    void setGroups(std::shared_ptr<const LibraryGroups> groups);
    // Liczba kafli na najwyższym poziomie („grp:…”) bez ukrytych systemów i rodzajów gier.
    [[nodiscard]] int groupCount(const QString& key) const;
    // Kolekcje z liczbą widocznych gier (zakładki Decka).
    [[nodiscard]] std::vector<std::pair<QString, int>> collectionSizes() const;
    // Zakładka Decka (8-14): klucz `filter` albo „col:<nazwa>” = gry jednej kolekcji.
    // „ser:<nazwa>” = tylko gry `only`, od najstarszej.
    void showTab(const QString& key, QSet<QString> only = {});
    // Serie, w których jest któraś z gier `ids`; także ukryte w widoku „Serie”, bo Deck ma własny wybór.
    struct SeriesTab {
        QString name;
        QSet<QString> games;  // tylko te z `ids`
        QString logo;
        QString picture;
    };
    [[nodiscard]] std::vector<SeriesTab> seriesWith(const QSet<QString>& ids) const;
    // Wejście w kafel grupy; false = wiersz jest grą.
    Q_INVOKABLE bool enter(int row);
    // Poziom wyżej: wiersz kafla, z którego wyszedł gracz; -1 = to już najwyższy poziom.
    Q_INVOKABLE int leave();
    // Wybór na karcie gry: {key, label, on}. Serie podobne do tytułu są pierwsze.
    // Klucze ulubionych gier (8-71), bez względu na filtry widoku.
    [[nodiscard]] QStringList favoriteGames() const;
    Q_INVOKABLE [[nodiscard]] QVariantList collectionChoices(const QString& gameId) const;
    Q_INVOKABLE [[nodiscard]] QVariantList seriesChoices(const QString& gameId) const;
    // Poprawka gracza: „auto” (brak), „none” (bez serii) albo „own”.
    Q_INVOKABLE [[nodiscard]] QString seriesMode(const QString& gameId) const;
    [[nodiscard]] QString crumbs() const;
    // Tło (hero) i logo: game_id → sha256 (hex) z lokalnej kopii.
    void setArt(std::map<std::string, std::string> hero, std::map<std::string, std::string> logo);
    // Ilustracje serii (8-6): `title_words` nazwy serii → plik lokalnej kopii; brak = ilustracja ogólna.
    void setPlatformLogos(QHash<QString, QString> logos);  // jak `SourcesModel::setLogos`
    void setSeriesArt(QHash<QString, QString> art);

    [[nodiscard]] const std::vector<api::LibraryItem>& items() const noexcept { return items_; }

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QString filter() const { return filter_; }
    void setFilter(const QString& filter);
    // Filtry każdej pozycji panelu (8-32): JSON {pozycja: {filtr: wartość}}, zapisywany jako ustawienie
    // gracza.
    void setFilters(const QString& json);
    // Gra → [koniec ostatniej gry, łączny czas], tylko gry uruchomione na tym komputerze.
    void setPlayed(QVariantMap played);
    // Ustawienia gracza (6b-18): „all”, „installed”, „missing”, „played”, „unplayed” i ukryte systemy (klucze
    // jak w `filter`).
    void setShow(const QString& show);
    void setInstalled(QSet<QString> ids);
    void setUnfinished(QSet<QString> ids);
    [[nodiscard]] int games() const { return static_cast<int>(items_.size()); }
    // Widoczne od następnego `setItems`.
    void setReleaseTitles(QHash<QString, QString> titles) { release_titles_ = std::move(titles); }
    void setHidden(QSet<QString> keys);
    // Serie ukryte w widoku „Serie” (8-7): „*” = wszystkie, inaczej lista nazw w JSON; pusty = żadna.
    void setHiddenSeries(const QString& value);
    Q_INVOKABLE [[nodiscard]] QStringList seriesNames() const;  // wszystkie, także ukryte
    // Własna kolejność gier w serii (8-54): JSON {nazwa serii: [gra…]}; reszta gier serii za nimi, według
    // daty.
    void setSeriesOrder(const QString& json);
    // Miejsce gry w jej serii: {name, place, count, manual}; puste = gra bez serii.
    Q_INVOKABLE [[nodiscard]] QVariantMap seriesPlace(const QString& gameId) const;
    // Nowa wartość ustawienia po przesunięciu gry o miejsce (`by` = -1 albo 1) wśród `shown`; 0 = powrót do
    // dat.
    [[nodiscard]] QString movedInSeries(const QString& name, const QStringList& shown, const QString& gameId,
                                        int by) const;
    [[nodiscard]] QStringList shownInSeries(const QString& gameId) const;
    [[nodiscard]] QStringList shownIds() const;  // gry bieżącego widoku, w kolejności
    void setHiddenFlags(std::uint32_t mask);     // `GameFlag`: gra z którymś z nich znika z listy
    void setSort(const QString& sort);           // „title”, „new”, „old”, „recent”, „time”, „size”
    [[nodiscard]] QString genre() const { return genre_; }
    void setGenre(const QString& v) { setFacet(genre_, v); }
    [[nodiscard]] QString decade() const { return decade_; }
    void setDecade(const QString& v) { setFacet(decade_, v); }
    [[nodiscard]] QString players() const { return players_; }
    void setPlayers(const QString& v) { setFacet(players_, v); }
    [[nodiscard]] QString region() const { return region_; }
    void setRegion(const QString& v) { setFacet(region_, v); }
    [[nodiscard]] QString developer() const { return developer_; }
    void setDeveloper(const QString& v) { setFacet(developer_, v); }
    // Kategoria albo platforma (8-93), klucz jak w `filter`.
    [[nodiscard]] QString platform() const { return platform_; }
    void setPlatform(const QString& v) { setFacet(platform_, v); }
    [[nodiscard]] int activeFilters() const {
        return int{!genre_.isEmpty()} + int{!decade_.isEmpty()} + int{!players_.isEmpty()} +
               int{!region_.isEmpty()} + int{!developer_.isEmpty()} + int{!platform_.isEmpty()};
    }
    Q_INVOKABLE void clearFilters();
    // Wartości filtra („genre”, „decade”, „players”, „region”, „developer”, „platform”) wśród gier, które
    // przechodzą pozostałe: {key, label, games}.
    Q_INVOKABLE [[nodiscard]] QVariantList facet(const QString& name) const;
    Q_INVOKABLE [[nodiscard]] QString facetLabel(const QString& name, const QString& key) const;
    [[nodiscard]] QString search() const { return search_; }
    void setSearch(const QString& search);
    [[nodiscard]] int count() const { return static_cast<int>(tiles_.size() + visible_.size()); }

    // Wiersz gry o `game_id` albo kafelka o kluczu z `keyAt` w bieżącym widoku; -1 = niewidoczny.
    Q_INVOKABLE [[nodiscard]] int rowOf(const QString& key) const;
    // `game_id`, a dla kafelka serii lub kolekcji `grp:` i nazwa; pusty = brak wiersza.
    Q_INVOKABLE [[nodiscard]] QString keyAt(int row) const;
    // Pierwszy wiersz następnej albo poprzedniej litery (7-26), a w liście po roku: roku. Zawija się.
    Q_INVOKABLE [[nodiscard]] int jump(int row, bool forward) const;
    // Grupy z `jump` po kolei: [{label, row}]. Pusta lista = kolejność nie idzie po literze ani roku.
    Q_INVOKABLE [[nodiscard]] QVariantList groups() const;
    // Dane wiersza jako mapa (szczegóły gry).
    Q_INVOKABLE [[nodiscard]] QVariantMap get(int row) const;

signals:
    void filterChanged();
    void searchChanged();
    void countChanged();
    void gamesChanged();
    void filtersChanged();
    void filtersEdited(const QString& json);  // zmiana gracza, do zapisania
    void crumbsChanged();
    // Serie i kolekcje z `setGroups` są już w widoku (drzewo serii dużej biblioteki powstaje w tle, 8-33).
    void grouped();
    // Lista przeładowana przez pracę w tle, nie przez gracza: widok wraca na swoje miejsce (8-25).
    void refreshed();
    void catalogChanged();

private:
    friend class LibraryNavigation;
    // `keep` = praca w tle: przy tych samych wierszach odświeżają się tylko ich dane.
    void rebuild(bool keep = false, bool resetting = false);
    void buildTrees();
    void buildSeriesAside();
    void sortVisible(std::vector<int>& rows, const QString& series = {}) const;
    void sortSeries(std::vector<int>& rows, const QString& name) const;
    struct Spot {
        QString name;
        std::vector<int> games;  // w kolejności serii, bez ukrytych
    };
    [[nodiscard]] Spot spotOf(const QString& gameId) const;
    [[nodiscard]] GroupTree::Rules unhidden() const;
    [[nodiscard]] std::int64_t released(int item) const;  // sekundy; bez daty = koniec listy
    [[nodiscard]] QString initial(int row) const;
    [[nodiscard]] bool inSeries() const;
    [[nodiscard]] const GroupTree* tree() const;
    [[nodiscard]] GroupTree::Path path() const { return stack_.empty() ? GroupTree::Path{} : stack_.back(); }
    // Pierwsza gra kafla, dla której `has` jest prawdą; -1 = żadna.
    [[nodiscard]] int pick(const GroupTree::Tile& tile, const std::function<bool(int)>& has) const;
    [[nodiscard]] QVariant tileData(const GroupTree::Tile& tile, int role) const;
    [[nodiscard]] std::vector<GroupTree::Tile> topTiles(const QString& key) const;
    [[nodiscard]] bool seriesHidden(const GroupTree::Tile& tile) const;
    [[nodiscard]] QString seriesPicture(const GroupTree::Tile& tile) const;
    [[nodiscard]] QString seriesLogo(const GroupTree::Tile& tile) const;
    void setFacet(QString& field, const QString& value);
    [[nodiscard]] std::array<std::pair<QString, QString*>, 6> facets();
    void loadFacets();  // zapamiętane dla `filter_`, bez przebudowy
    void keepFacets();
    [[nodiscard]] qint64 played(int item, int what) const;  // 0 = kiedy, 1 = jak długo
    // `skip` = filtr, którego wartości właśnie są liczone.
    [[nodiscard]] bool passes(std::size_t i, const QString& skip = {}) const;
    [[nodiscard]] bool shown(const api::LibraryItem& g) const;
    struct Facets {
        QString genre, decade, players, region, developer, platform;
    };
    [[nodiscard]] bool matches(std::size_t i, const Facets& facets, const QString& skip = {}) const;
    QHash<QString, QStringList> collections_by_game_;

    std::vector<api::LibraryItem> items_;
    std::vector<QStringList> genres_;  // klucze gatunków, równolegle do `items_`
    std::map<std::string, std::string> hero_;
    std::map<std::string, std::string> logo_;
    QHash<QString, QString> series_art_;
    std::shared_ptr<const LibraryGroups> groups_ = std::make_shared<const LibraryGroups>();
    GroupTree series_;
    int series_wanted_ = 0;         // rośnie z każdą zmianą gier albo serii
    bool series_late_ = false;      // `series_` nie ma jeszcze ostatnich serii
    std::future<void> series_job_;  // koniec modelu czeka na niego
    GroupTree collections_;
    std::vector<GroupTree::Path> stack_;  // otwarte kafle, ostatni = bieżący
    std::vector<GroupTree::Tile> tiles_;  // wiersze przed grami
    std::vector<char> members_;           // gry bieżącej grupy (dla `facet`); puste = widok bez grup
    std::vector<int> visible_;
    QString filter_;
    QString show_;
    [[nodiscard]] bool titled(const api::LibraryItem& g, const QString& needle) const;

    QSet<QString> only_;  // gry otwartej serii w Decku; pusty = bez ograniczenia
    QString only_name_;   // jej nazwa
    QHash<QString, QStringList> series_order_;
    void statusChanged();
    QSet<QString> installed_;
    QSet<QString> unfinished_;
    QHash<QString, QString> release_titles_;  // gra → tytuły innych wydań
    QSet<QString> hidden_;
    QSet<QString> marked_series_;  // ukryte, a przy `hide_all_series_` jedyne widoczne
    bool hide_all_series_ = false;
    std::uint32_t hidden_flags_ = 0;
    QHash<QString, QString> platform_logos_;
    QString sort_;
    QString genre_;
    QString decade_;
    QString players_;
    QString region_;
    QString developer_;
    QString platform_;
    QJsonObject saved_;  // filtry wszystkich pozycji panelu
    QVariantMap played_;
    QString search_;
};

// Panel boczny: „Wszystkie”, źródła sklepów, potem systemy po nazwie. Wpisy bez gier są pomijane.
class SourcesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("dostępny przez AppState.sources")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role { KeyRole = Qt::UserRole + 1, LabelRole, CountRole, LogoRole };

    explicit SourcesModel(QObject* parent = nullptr);

    void rebuild(const std::vector<api::LibraryItem>& items, const QSet<QString>& hidden = {},
                 std::uint32_t hidden_flags = 0, int series = 0, int collections = 0);
    // Klucz pozycji → SHA-256 pliku logo (z „/kolor”) albo ścieżka własnego pliku gracza; brak wpisu = nazwa.
    void setLogos(QHash<QString, QString> logos);
    [[nodiscard]] static QString logoUrl(const QString& logo);
    [[nodiscard]] QString logo(const QString& key) const {
        return logoUrl(logos_.value(key));
    }  // adres obrazka; pusty = nie ma logo

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int count() const { return static_cast<int>(entries_.size()); }

    Q_INVOKABLE [[nodiscard]] QString keyAt(int row) const;
    Q_INVOKABLE [[nodiscard]] QString labelAt(int row) const;
    Q_INVOKABLE [[nodiscard]] int gamesAt(int row) const;
    // -1 = nie ma takiego źródła.
    Q_INVOKABLE [[nodiscard]] int rowOf(const QString& key) const;

signals:
    void countChanged();

protected:
    struct Entry {
        QString key;
        QString label;
        int count = 0;
        bool operator==(const Entry&) const = default;
    };
    void replace(std::vector<Entry> next);
    std::vector<Entry> entries_;

private:
    [[nodiscard]] static QString picture(const Entry& e);

    QHash<QString, QString> logos_;
};

// Menu biblioteki (8-93), wspólne dla pulpitu i TV. Pulpit: jedna lista, otwarta kategoria ma pod sobą
// platformy. TV: dwa poziomy kafelków, `depth` 0 = menu, 1 = wnętrze kategorii, 2 = gry.
class LibraryNavigation : public SourcesModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("dostępny przez AppState.navigation")
    Q_PROPERTY(int depth READ depth NOTIFY moved)
    Q_PROPERTY(int position READ position NOTIFY moved)
    Q_PROPERTY(QString heading READ heading NOTIFY moved)
    Q_PROPERTY(QString place READ place NOTIFY moved)
public:
    enum { ChildRole = LogoRole + 1 };  // platforma pod otwartą kategorią

    explicit LibraryNavigation(LibraryModel& library, SourcesModel& sources);
    void setTree(bool tree);  // pulpit
    [[nodiscard]] int depth() const { return tree_ ? 2 : depth_; }
    [[nodiscard]] int position() const { return std::max(0, rowOf(selected_)); }
    [[nodiscard]] QString heading() const;
    // Oglądane miejsce: „Konsole › SNES”.
    [[nodiscard]] QString place() const;
    Q_INVOKABLE void highlight(int row);
    Q_INVOKABLE void choose(int row);
    Q_INVOKABLE bool back();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void showAll();
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
signals:
    void moved();

private:
    void refresh();
    void display();
    void followFilter();
    [[nodiscard]] QString categoryOf(const QString& key) const;
    [[nodiscard]] static QString labelIn(const std::vector<Entry>& list, const QString& key);
    LibraryModel& library_;
    SourcesModel& sources_;
    std::vector<Entry> root_;
    QHash<QString, std::vector<Entry>> children_;
    bool tree_ = true;
    int depth_ = 0;
    QString category_;  // otwarta kategoria; pusta = żadna
    QString selected_;
};

}  // namespace es::ui
