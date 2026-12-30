#include "es/ui/library_model.hpp"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace es::ui {

namespace {

QString qs(const std::string& s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

QString source_key(const api::LibraryItem& g) {
    return QStringLiteral("src:") + qs(std::string(api::to_string(g.source)));
}

QString system_key(const api::LibraryItem& g) {
    return g.system_id ? QStringLiteral("sys:") + qs(*g.system_id) : QString();
}

// Klucz pozycji panelu, w której leży gra: system albo sklep.
QString item_key(const api::LibraryItem& g) {
    return g.system_id ? system_key(g) : source_key(g);
}

QString source_label(api::GameSource s) {
    switch (s) {
        case api::GameSource::gog:
            return QStringLiteral("GOG");
        case api::GameSource::steam:
            return QStringLiteral("Steam");
        case api::GameSource::emu:
            return QStringLiteral("Emulacja");
    }
    return {};
}

bool has_flag(const api::LibraryItem& g, std::uint32_t mask) {
    return std::ranges::any_of(g.flags, [mask](api::GameFlag f) { return (api::mask_bit(f) & mask) != 0U; });
}

// GOG i LaunchBox nazywają to samo różnie: nazwa ze źródła (małe litery) → klucz filtra i polska nazwa.
// Gatunek spoza listy zostaje pod nazwą ze źródła.
struct Genre {
    const char* name;
    const char* key;
    const char* label;
};
constexpr auto kGenres = std::to_array<Genre>({
    {"action", "action", "Akcja"},
    {"adventure", "adventure", "Przygodowe"},
    {"arcade", "arcade", "Zręcznościowe"},
    {"beat 'em up", "beat", "Chodzone bijatyki"},
    {"board game", "board", "Planszowe"},
    {"building", "management", "Zarządzanie i budowa"},
    {"casino", "casino", "Kasyno"},
    {"comedy", "comedy", "Komedia"},
    {"compilation", "compilation", "Składanki"},
    {"construction and management simulation", "management", "Zarządzanie i budowa"},
    {"detective-mystery", "detective", "Detektywistyczne"},
    {"economic", "management", "Zarządzanie i budowa"},
    {"education", "education", "Edukacyjne"},
    {"exploration", "exploration", "Eksploracja"},
    {"fighting", "fighting", "Bijatyki"},
    {"flight simulator", "flight", "Symulatory lotu"},
    {"fpp", "fpp", "Pierwsza osoba"},
    {"historical", "historical", "Historyczne"},
    {"life simulation", "life", "Symulatory życia"},
    {"managerial", "management", "Zarządzanie i budowa"},
    {"music", "music", "Muzyczne"},
    {"open world", "openworld", "Otwarty świat"},
    {"party", "party", "Imprezowe"},
    {"pinball", "pinball", "Pinball"},
    {"platform", "platform", "Platformowe"},
    {"platformer", "platform", "Platformowe"},
    {"point-and-click", "pointclick", "Wskaż i kliknij"},
    {"puzzle", "puzzle", "Logiczne"},
    {"quiz", "quiz", "Quizy"},
    {"racing", "racing", "Wyścigi"},
    {"rally", "racing", "Wyścigi"},
    {"real-time", "realtime", "Czas rzeczywisty"},
    {"role-playing", "rpg", "Fabularne (RPG)"},
    {"sandbox", "openworld", "Otwarty świat"},
    {"sci-fi", "scifi", "Science fiction"},
    {"shooter", "shooter", "Strzelanki"},
    {"simulation", "simulation", "Symulatory"},
    {"sports", "sports", "Sportowe"},
    {"stealth", "stealth", "Skradanki"},
    {"strategy", "strategy", "Strategiczne"},
    {"tactical", "tactical", "Taktyczne"},
    {"tpp", "tpp", "Trzecia osoba"},
    {"turn-based", "turnbased", "Turowe"},
    {"vehicle simulation", "vehicle", "Symulatory pojazdów"},
});

QString genre_key(const std::string& name) {
    const QString low = qs(name).toLower();
    const auto it =
        std::ranges::find_if(kGenres, [&](const Genre& g) { return low == QLatin1String(g.name); });
    return it != kGenres.end() ? QString::fromLatin1(it->key) : low;
}

QString genre_label(const QString& key) {
    const auto it =
        std::ranges::find_if(kGenres, [&](const Genre& g) { return key == QLatin1String(g.key); });
    return it != kGenres.end() ? QString::fromUtf8(it->label) : key.left(1).toUpper() + key.mid(1);
}

// Nazwy regionów No-Intro po polsku; pozostałe („USA”, „Hong Kong”…) brzmią tak samo.
QString region_label(const QString& key) {
    static const QHash<QString, QString> kNames{
        {QStringLiteral("Europe"), QStringLiteral("Europa")},
        {QStringLiteral("Japan"), QStringLiteral("Japonia")},
        {QStringLiteral("World"), QStringLiteral("Cały świat")},
        {QStringLiteral("Taiwan"), QStringLiteral("Tajwan")},
        {QStringLiteral("Germany"), QStringLiteral("Niemcy")},
        {QStringLiteral("Asia"), QStringLiteral("Azja")},
        {QStringLiteral("Brazil"), QStringLiteral("Brazylia")},
        {QStringLiteral("France"), QStringLiteral("Francja")},
        {QStringLiteral("China"), QStringLiteral("Chiny")},
        {QStringLiteral("Spain"), QStringLiteral("Hiszpania")},
        {QStringLiteral("Canada"), QStringLiteral("Kanada")},
        {QStringLiteral("Italy"), QStringLiteral("Włochy")},
        {QStringLiteral("Russia"), QStringLiteral("Rosja")},
        {QStringLiteral("Netherlands"), QStringLiteral("Holandia")},
        {QStringLiteral("Sweden"), QStringLiteral("Szwecja")},
        {QStringLiteral("UK"), QStringLiteral("Wielka Brytania")},
        {QStringLiteral("Argentina"), QStringLiteral("Argentyna")},
        {QStringLiteral("Denmark"), QStringLiteral("Dania")},
        {QStringLiteral("India"), QStringLiteral("Indie")},
        {QStringLiteral("Finland"), QStringLiteral("Finlandia")},
        {QStringLiteral("Portugal"), QStringLiteral("Portugalia")},
        {QStringLiteral("Switzerland"), QStringLiteral("Szwajcaria")},
        {QStringLiteral("Greece"), QStringLiteral("Grecja")},
        {QStringLiteral("Belgium"), QStringLiteral("Belgia")},
        {QStringLiteral("Mexico"), QStringLiteral("Meksyk")},
        {QStringLiteral("New Zealand"), QStringLiteral("Nowa Zelandia")},
        {QStringLiteral("Hungary"), QStringLiteral("Węgry")}};
    return kNames.value(key, key);
}

QString decade_key(const api::LibraryItem& g) {
    return g.year ? QString::number(*g.year / 10 * 10) : QString();
}

constexpr QLatin1StringView kSeriesKey{"grp:series"};
constexpr QLatin1StringView kCollectionsKey{"grp:collections"};
constexpr QLatin1StringView kCollection{"col:"};
constexpr QLatin1StringView kFavorites{"fav:"};
constexpr QLatin1StringView kFavoriteName{"ulubione"};

constexpr QLatin1StringView kAll{"Wszystkie"};

// Nazwa kategorii albo platformy o kluczu z menu.
QString place_label(const QString& key) {
    static const QHash<QString, QString> names{{QStringLiteral("fam:pc"), QStringLiteral("PC")},
                                               {QStringLiteral("fam:console"), QStringLiteral("Konsole")},
                                               {QStringLiteral("fam:computer"), QStringLiteral("Komputery")},
                                               {QStringLiteral("fam:arcade"), QStringLiteral("Arcade")},
                                               {QStringLiteral("src:steam"), QStringLiteral("Steam")},
                                               {QStringLiteral("src:gog"), QStringLiteral("GOG")},
                                               {QStringLiteral("sys:fbneo"), QStringLiteral("FBNeo")}};
    return names.value(key, key.mid(4).toUpper());
}

// Rodzaj platformy (8-21): „fam:console”, „fam:computer”, „fam:arcade”; gry z GOG i Steama to „fam:pc”.
QString family_key(const api::LibraryItem& g) {
    static const QHash<QString, QString> families = [] {
        QHash<QString, QString> out;
        QFile file(QStringLiteral(":/emustart/systems.json"));
        if (file.open(QIODevice::ReadOnly)) {
            for (const auto s :
                 QJsonDocument::fromJson(file.readAll())[QStringLiteral("systems")].toArray()) {
                out.insert(s[QStringLiteral("id")].toString(),
                           QStringLiteral("fam:") + s[QStringLiteral("family")].toString());
            }
        }
        return out;
    }();
    if (g.system_id) {
        return families.value(qs(*g.system_id));
    }
    return g.source == api::GameSource::emu ? QString() : QStringLiteral("fam:pc");
}

// Gatunek → ilustracja ogólna serii (`assets/brand/series/<nazwa>.jpg`); pusty = gatunek nic nie mówi.
QLatin1StringView picture_kind(const QString& genre) {
    static const QHash<QString, QLatin1StringView> kinds = [] {
        QHash<QString, QLatin1StringView> out;
        const auto add = [&](QLatin1StringView kind, std::initializer_list<const char*> genres) {
            for (const char* g : genres) {
                out.insert(QString::fromLatin1(g), kind);
            }
        };
        add(QLatin1StringView("shooter"), {"shooter", "fpp", "scifi", "flight"});
        add(QLatin1StringView("platform"), {"platform", "arcade", "pinball"});
        add(QLatin1StringView("racing"), {"racing", "vehicle"});
        add(QLatin1StringView("sports"), {"sports"});
        add(QLatin1StringView("fighting"), {"fighting", "beat"});
        add(QLatin1StringView("rpg"), {"rpg", "adventure", "exploration", "openworld"});
        add(QLatin1StringView("strategy"), {"strategy", "tactical", "turnbased", "management", "historical"});
        add(QLatin1StringView("puzzle"), {"puzzle", "board", "casino", "quiz", "education"});
        add(QLatin1StringView("music"), {"music", "party"});
        add(QLatin1StringView("mystery"), {"detective", "pointclick", "stealth"});
        return out;
    }();
    return kinds.value(genre);
}

// 1 gra, 2 gry, 5 gier, 12 gier, 22 gry.
QString games_text(std::size_t n) {
    const auto last = n % 10;
    const bool few = last >= 2 && last <= 4 && (n % 100 < 12 || n % 100 > 14);
    return QString::number(n) + (n == 1 ? QStringLiteral(" gra")
                                 : few  ? QStringLiteral(" gry")
                                        : QStringLiteral(" gier"));
}

QString folded(const std::string& name) {
    return qs(name).toCaseFolded();
}

}  // namespace

LibraryModel::LibraryModel(QObject* parent) : QAbstractListModel(parent) {}

void LibraryModel::setItems(std::vector<api::LibraryItem> items) {
    // Ta sama lista gier (np. po pobraniu okładki): drzewa grup zostają.
    const bool same = std::ranges::equal(items, items_, {}, &api::LibraryItem::id, &api::LibraryItem::id);
    if (!same) {
        beginResetModel();
    }
    items_ = std::move(items);
    genres_.assign(items_.size(), {});
    for (std::size_t i = 0; i < items_.size(); ++i) {
        for (const std::string& g : items_[i].genres) {
            if (const QString key = genre_key(g); !genres_[i].contains(key)) {
                genres_[i].append(key);
            }
        }
    }
    if (!same) {
        buildTrees();
    }
    rebuild(true, !same);
    emit catalogChanged();
    if (!same) {
        emit gamesChanged();
    }
}

void LibraryModel::buildTrees() {
    ++series_wanted_;
    series_late_ = false;
    series_.build_series(items_, groups_->series);
    collections_.build_collections(items_, groups_->collections);
    members_.clear();
}

void LibraryModel::setGroups(std::shared_ptr<const LibraryGroups> groups) {
    constexpr std::size_t kQuick = 2000;  // tyle gier układa się w kilkanaście ms
    groups_ = std::move(groups);
    collections_by_game_.clear();
    for (const auto& entry : groups_->collections) {
        if (entry.member) {
            auto& names = collections_by_game_[qs(entry.game)];
            const auto key = qs(entry.name).toCaseFolded();
            if (!names.contains(key)) {
                names.append(key);
            }
        }
    }
    const bool list = filter_ == kFavorites || filter_.startsWith(kCollection);
    if (items_.size() <= kQuick) {
        buildTrees();
        if (list || tree() != nullptr) {
            rebuild(true);
        }
        emit grouped();
        return;
    }
    ++series_wanted_;
    series_late_ = true;
    collections_.build_collections(items_, groups_->collections);
    if (list || filter_ == kCollectionsKey) {
        rebuild(true);
    }
    emit catalogChanged();
    if (!series_job_.valid()) {
        buildSeriesAside();
    }
}

// Drzewo serii 34 tys. gier liczy się ok. 0,3 s, a przy rozpoznawaniu serii co chwilę od nowa.
void LibraryModel::buildSeriesAside() {
    series_job_ =
        std::async(std::launch::async, [this, items = items_, groups = groups_, wanted = series_wanted_] {
            auto made = std::make_shared<GroupTree>();
            made->build_series(items, groups->series);
            QMetaObject::invokeMethod(
                this,
                [this, made, wanted] {
                    series_job_.get();
                    if (wanted == series_wanted_) {
                        series_ = std::move(*made);
                        series_late_ = false;
                        if (inSeries()) {
                            members_.clear();
                            rebuild(true);
                        }
                        emit grouped();
                    } else if (series_late_) {
                        buildSeriesAside();  // w tym czasie przyszły nowsze serie
                    }
                },
                Qt::QueuedConnection);
        });
}

bool LibraryModel::inSeries() const {
    return filter_ == kSeriesKey;
}

const GroupTree* LibraryModel::tree() const {
    return inSeries() ? &series_ : filter_ == kCollectionsKey ? &collections_ : nullptr;
}

std::vector<GroupTree::Tile> LibraryModel::topTiles(const QString& key) const {
    const GroupTree& t = key == kSeriesKey ? series_ : collections_;
    return t.level({}, unhidden()).tiles;
}

GroupTree::Rules LibraryModel::unhidden() const {
    return {.shown =
                [this](int i) {
                    const api::LibraryItem& g = items_[static_cast<std::size_t>(i)];
                    return !hidden_.contains(item_key(g)) && !has_flag(g, hidden_flags_);
                },
            .found = [](int) { return true; },
            .named = [](const std::string&) { return false; }};
}

void LibraryModel::setSeriesOrder(const QString& json) {
    QHash<QString, QStringList> order;
    const QJsonObject all = QJsonDocument::fromJson(json.toUtf8()).object();
    for (auto it = all.begin(); it != all.end(); ++it) {
        for (const auto v : it.value().toArray()) {
            order[it.key()].append(v.toString());
        }
    }
    if (order != series_order_) {
        series_order_ = std::move(order);
        if (inSeries() || !only_.isEmpty()) {
            rebuild(true);
        }
    }
}

void LibraryModel::sortSeries(std::vector<int>& rows, const QString& name) const {
    std::unordered_map<std::string, qsizetype> own;
    const QStringList order = series_order_.value(name);
    for (qsizetype i = 0; i < order.size(); ++i) {
        own.emplace(order[i].toStdString(), i);
    }
    std::ranges::stable_sort(rows, {}, [&](int i) {
        const auto at = own.find(items_[static_cast<std::size_t>(i)].id);
        return std::pair(at != own.end() ? at->second : order.size(), released(i));
    });
}

// Najwęższa seria z tą grą; otwarta w widoku ma pierwszeństwo, bo gra bywa w kilku.
LibraryModel::Spot LibraryModel::spotOf(const QString& gameId) const {
    const auto game = std::ranges::find(items_, gameId.toStdString(), &api::LibraryItem::id);
    if (game == items_.end()) {
        return {};
    }
    const int item = static_cast<int>(game - items_.begin());
    const auto below = [&](GroupTree::Path at) -> Spot {
        for (;;) {
            GroupTree::Level level = series_.level(at, unhidden());
            if (!at.empty() && std::ranges::contains(level.games, item)) {
                Spot out{qs(at.back()), std::move(level.games)};
                sortSeries(out.games, out.name);
                return out;
            }
            const auto tile = std::ranges::find_if(
                level.tiles, [&](const GroupTree::Tile& t) { return std::ranges::contains(t.games, item); });
            if (tile == level.tiles.end() || tile->path.size() <= at.size()) {
                return {};
            }
            at = tile->path;
        }
    };
    Spot out = inSeries() ? below(path()) : Spot{};
    return out.games.empty() ? below({}) : out;
}

QVariantMap LibraryModel::seriesPlace(const QString& gameId) const {
    const QStringList games = shownInSeries(gameId);
    if (games.size() < 2) {
        return {};
    }
    const QString name = spotOf(gameId).name;
    return {{QStringLiteral("name"), name},
            {QStringLiteral("place"), games.indexOf(gameId) + 1},
            {QStringLiteral("count"), games.size()},
            {QStringLiteral("manual"), series_order_.contains(name)}};
}

QStringList LibraryModel::shownInSeries(const QString& gameId) const {
    QStringList out;
    for (const int i : spotOf(gameId).games) {
        const api::LibraryItem& g = items_[static_cast<std::size_t>(i)];
        if (shown(g) || qs(g.id) == gameId) {
            out.append(qs(g.id));
        }
    }
    return out;
}

QStringList LibraryModel::shownIds() const {
    QStringList out;
    for (const int i : visible_) {
        out.append(qs(items_[static_cast<std::size_t>(i)].id));
    }
    return out;
}

QString LibraryModel::movedInSeries(const QString& name, const QStringList& shown, const QString& gameId,
                                    int by) const {
    QHash<QString, QStringList> order = series_order_;
    if (by == 0) {
        order.remove(name);
    } else {
        const qsizetype at = shown.indexOf(gameId);
        const qsizetype to = at + by;
        if (at >= 0 && to >= 0 && to < shown.size()) {
            // Cała seria, także gry niewidoczne: zapisane na swoich miejscach, pozostałe według daty.
            std::vector<int> games = spotOf(gameId).games;
            for (const GroupTree::Tile& t : topTiles(kSeriesKey)) {
                if (qs(t.path.back()) == name) {
                    games = t.games;
                }
            }
            sortSeries(games, name);
            QStringList& all = order[name];
            for (const int i : games) {
                if (const QString id = qs(items_[static_cast<std::size_t>(i)].id); !all.contains(id)) {
                    all.append(id);
                }
            }
            all.removeAll(gameId);
            all.insert(all.indexOf(shown[to]) + (by > 0 ? 1 : 0), gameId);
        }
    }
    if (order.isEmpty()) {
        return {};
    }
    QJsonObject out;
    for (auto it = order.cbegin(); it != order.cend(); ++it) {
        out.insert(it.key(), QJsonArray::fromStringList(it.value()));
    }
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

// Kafel bywa podgrupą, gdy reszta jego świata odpadła przez filtry: liczy się każda nazwa na ścieżce.
bool LibraryModel::seriesHidden(const GroupTree::Tile& tile) const {
    return hide_all_series_ !=
           std::ranges::any_of(tile.path, [this](const auto& n) { return marked_series_.contains(qs(n)); });
}

int LibraryModel::groupCount(const QString& key) const {
    if (key == kSeriesKey && hide_all_series_ && marked_series_.isEmpty()) {
        return 0;
    }
    const auto tiles = topTiles(key);
    return static_cast<int>(
        std::ranges::count_if(tiles, [&](const auto& t) { return key != kSeriesKey || !seriesHidden(t); }));
}

std::vector<std::pair<QString, int>> LibraryModel::collectionSizes() const {
    std::vector<std::pair<QString, int>> out;
    for (const GroupTree::Tile& t : topTiles(kCollectionsKey)) {
        out.emplace_back(qs(t.path.back()), static_cast<int>(t.games.size()));
    }
    return out;
}

std::vector<LibraryModel::SeriesTab> LibraryModel::seriesWith(const QSet<QString>& ids) const {
    std::vector<SeriesTab> out;
    if (ids.isEmpty()) {
        return out;
    }
    for (const GroupTree::Tile& t : topTiles(kSeriesKey)) {
        QSet<QString> games;
        for (const int g : t.games) {
            if (const QString id = qs(items_[static_cast<std::size_t>(g)].id); ids.contains(id)) {
                games.insert(id);
            }
        }
        if (games.isEmpty()) {
            continue;
        }
        // Ta sama seria bywa jedyną widoczną częścią kilku światów: jedna zakładka na nazwę.
        const QString name = qs(t.path.back());
        if (const auto same = std::ranges::find(out, name, &SeriesTab::name); same != out.end()) {
            same->games.unite(games);
        } else {
            out.push_back({name, std::move(games), seriesLogo(t), seriesPicture(t)});
        }
    }
    return out;
}

void LibraryModel::showTab(const QString& key, QSet<QString> only) {
    const bool collection = key.startsWith(kCollection);
    const bool changed = only != only_;
    only_ = std::move(only);
    only_name_ = only_.isEmpty() ? QString() : key.section(QLatin1Char(':'), 1);
    const QString filter = collection ? QString(kCollectionsKey) : only_.isEmpty() ? key : QString();
    if (changed && filter == filter_) {
        rebuild();
    }
    setFilter(filter);
    const std::vector<GroupTree::Path> stack =
        collection ? std::vector<GroupTree::Path>{{key.mid(kCollection.size()).toStdString()}}
                   : std::vector<GroupTree::Path>{};
    if (stack != stack_) {
        stack_ = stack;
        rebuild();
        emit crumbsChanged();
    }
}

QStringList LibraryModel::seriesNames() const {
    QStringList out;
    for (const GroupTree::Tile& t : topTiles(kSeriesKey)) {
        out.append(qs(t.path.back()));
    }
    std::ranges::sort(
        out, [](const QString& a, const QString& b) { return QString::localeAwareCompare(a, b) < 0; });
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

void LibraryModel::setHiddenSeries(const QString& value) {
    const bool all = value.startsWith(QLatin1Char('*'));
    QSet<QString> names;
    for (const auto v : QJsonDocument::fromJson(value.mid(all ? 1 : 0).toUtf8()).array()) {
        names.insert(v.toString());
    }
    if (all != hide_all_series_ || names != marked_series_) {
        hide_all_series_ = all;
        marked_series_ = std::move(names);
        rebuild(true);
        emit catalogChanged();
    }
}

bool LibraryModel::enter(int row) {
    if (row < 0 || std::cmp_greater_equal(row, tiles_.size())) {
        return false;
    }
    stack_.push_back(GroupTree::Path(tiles_[static_cast<std::size_t>(row)].path));
    rebuild();
    emit crumbsChanged();
    return true;
}

int LibraryModel::leave() {
    if (stack_.empty()) {
        return -1;
    }
    const GroupTree::Path left = std::move(stack_.back());
    stack_.pop_back();
    rebuild();
    emit crumbsChanged();
    const auto it = std::ranges::find(tiles_, left, &GroupTree::Tile::path);
    return it != tiles_.end() ? static_cast<int>(it - tiles_.begin()) : 0;
}

QString LibraryModel::crumbs() const {
    QStringList names;
    for (const GroupTree::Path& p : stack_) {
        names.append(qs(p.back()));
    }
    return names.join(QStringLiteral(" › "));
}

QStringList LibraryModel::favoriteGames() const {
    QStringList out;
    for (const api::LibraryItem& g : items_) {
        if (collections_by_game_.value(qs(g.id)).contains(kFavoriteName)) {
            out.push_back(qs(g.id));
        }
    }
    return out;
}

QVariantList LibraryModel::collectionChoices(const QString& gameId) const {
    const std::string id = gameId.toStdString();
    std::map<QString, std::pair<QString, bool>> found;
    for (const api::CollectionEntry& c : groups_->collections) {
        if (c.member) {
            auto& [name, on] = found.try_emplace(folded(c.name), qs(c.name), false).first->second;
            on = on || c.game == id;
        }
    }
    QVariantList out;
    for (const auto& [key, v] : found) {
        out.append(QVariantMap{{QStringLiteral("key"), v.first},
                               {QStringLiteral("label"), v.first},
                               {QStringLiteral("on"), v.second}});
    }
    return out;
}

QVariantList LibraryModel::seriesChoices(const QString& gameId) const {
    const std::string id = gameId.toStdString();
    const auto game = std::ranges::find(items_, id, &api::LibraryItem::id);
    const QString title = game != items_.end() ? qs(game->title).toCaseFolded() : QString();
    std::map<QString, std::pair<QString, bool>> found;
    for (const api::GameSeries& s : groups_->series) {
        if (s.series && !s.target.starts_with("series:")) {
            for (const std::string& name : *s.series) {
                auto& [label, on] = found.try_emplace(folded(name), qs(name), false).first->second;
                on = on || s.target == id;
            }
        }
    }
    struct Choice {
        int rank;
        QString name;
        bool on;
    };
    std::vector<Choice> rows;
    rows.reserve(found.size());
    for (const auto& [key, v] : found) {
        // Podobna: pierwsze słowo nazwy (co najmniej 3 litery) jest osobnym słowem w tytule.
        const QString word = key.section(QLatin1Char(' '), 0, 0);
        const bool like = word.size() >= 3 && (QLatin1Char(' ') + title + QLatin1Char(' '))
                                                  .contains(QLatin1Char(' ') + word + QLatin1Char(' '));
        rows.push_back({v.second ? 0 : like ? 1 : 2, v.first, v.second});
    }
    std::ranges::sort(rows, [](const Choice& a, const Choice& b) {
        return a.rank != b.rank ? a.rank < b.rank : QString::localeAwareCompare(a.name, b.name) < 0;
    });
    QVariantList out;
    for (const Choice& c : rows) {
        out.append(QVariantMap{{QStringLiteral("key"), c.name},
                               {QStringLiteral("label"), c.name},
                               {QStringLiteral("on"), c.on}});
    }
    return out;
}

QString LibraryModel::seriesMode(const QString& gameId) const {
    const auto it = std::ranges::find(groups_->series, gameId.toStdString(), &api::GameSeries::target);
    return it == groups_->series.end() || !it->manual ? QStringLiteral("auto")
           : it->series && it->series->empty()        ? QStringLiteral("none")
                                                      : QStringLiteral("own");
}

bool LibraryModel::titled(const api::LibraryItem& g, const QString& needle) const {
    return qs(g.title).contains(needle, Qt::CaseInsensitive) ||
           release_titles_.value(qs(g.id)).contains(needle, Qt::CaseInsensitive);
}

bool LibraryModel::shown(const api::LibraryItem& g) const {
    if (hidden_.contains(item_key(g)) || has_flag(g, hidden_flags_) ||
        (show_ == QStringLiteral("installed") && !installed_.contains(qs(g.id))) ||
        (show_ == QStringLiteral("missing") && installed_.contains(qs(g.id))) ||
        (show_ == QStringLiteral("played") && !played_.contains(qs(g.id))) ||
        (show_ == QStringLiteral("unplayed") && played_.contains(qs(g.id)))) {
        return false;
    }
    if (!only_.isEmpty() && !only_.contains(qs(g.id))) {
        return false;
    }
    return true;
}

bool LibraryModel::passes(std::size_t i, const QString& skip) const {
    const auto& g = items_[i];
    if (!shown(g)) {
        return false;
    }
    if (filter_ == kFavorites) {
        if (!collections_by_game_.value(qs(g.id)).contains(kFavoriteName)) {
            return false;
        }
    } else if (filter_.startsWith(kCollection)) {
        if (!collections_by_game_.value(qs(g.id)).contains(filter_.sliced(kCollection.size()))) {
            return false;
        }
    } else if (tree() != nullptr) {
        if (skip != QStringLiteral("search") && i < members_.size() && members_[i] == 0) {
            return false;
        }
    } else if (!filter_.isEmpty() && filter_ != source_key(g) && filter_ != system_key(g) &&
               filter_ != family_key(g)) {
        return false;
    }
    return matches(i, {genre_, decade_, players_, region_, developer_, platform_}, skip);
}

bool LibraryModel::matches(std::size_t i, const Facets& facets, const QString& skip) const {
    const auto& g = items_[i];
    if (!facets.genre.isEmpty() && skip != QStringLiteral("genre") && !genres_[i].contains(facets.genre)) {
        return false;
    }
    if (!facets.decade.isEmpty() && skip != QStringLiteral("decade") && facets.decade != decade_key(g)) {
        return false;
    }
    if (!facets.players.isEmpty() && skip != QStringLiteral("players") &&
        g.players.value_or(0) < facets.players.toInt()) {
        return false;
    }
    if (!facets.region.isEmpty() && skip != QStringLiteral("region") &&
        std::ranges::find(g.regions, facets.region.toStdString()) == g.regions.end()) {
        return false;
    }
    if (!facets.developer.isEmpty() && skip != QStringLiteral("developer") &&
        g.developer.value_or(std::string()) != facets.developer.toStdString()) {
        return false;
    }
    if (!facets.platform.isEmpty() && skip != QStringLiteral("platform") && facets.platform != item_key(g) &&
        facets.platform != family_key(g)) {
        return false;
    }
    const QString needle = skip == QStringLiteral("search") ? QString() : search_.trimmed();
    return needle.isEmpty() || titled(g, needle);
}

void LibraryModel::rebuild(bool keep, bool resetting) {
    const int before = count();
    const std::size_t depth = stack_.size();
    std::vector<int> rows;
    std::vector<GroupTree::Tile> tiles;
    members_.clear();
    if (const GroupTree* t = tree(); t != nullptr) {
        while (!stack_.empty() && !t->has(stack_.back())) {
            stack_.pop_back();  // grupa zniknęła, np. po zmianie serii na innym urządzeniu
        }
        const QString needle = search_.trimmed();
        std::vector<char> known(items_.size(), 2);  // gra bywa w kilku grupach, filtr liczony raz
        auto level = t->level(
            path(), {.shown =
                         [&](int i) {
                             char& k = known[static_cast<std::size_t>(i)];
                             if (k == 2) {
                                 k = passes(static_cast<std::size_t>(i), QStringLiteral("search")) ? 1 : 0;
                             }
                             return k == 1;
                         },
                     .found =
                         [&](int i) {
                             return needle.isEmpty() || titled(items_[static_cast<std::size_t>(i)], needle);
                         },
                     .named =
                         [&](const std::string& name) {
                             return !needle.isEmpty() && qs(name).contains(needle, Qt::CaseInsensitive);
                         }});
        rows = std::move(level.games);
        tiles = std::move(level.tiles);
        if (inSeries() && stack_.empty()) {
            std::erase_if(tiles, [this](const GroupTree::Tile& x) { return seriesHidden(x); });
        }
        std::ranges::sort(tiles, [](const GroupTree::Tile& a, const GroupTree::Tile& b) {
            return QString::localeAwareCompare(qs(a.path.back()), qs(b.path.back())) < 0;
        });
        members_.assign(items_.size(), 0);
        for (const int i : t->games(path())) {
            members_[static_cast<std::size_t>(i)] = 1;
        }
    } else {
        stack_.clear();
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (passes(i)) {
                rows.push_back(static_cast<int>(i));
            }
        }
    }
    sortVisible(rows, !only_.isEmpty() ? only_name_ : stack_.empty() ? QString() : qs(stack_.back().back()));
    const bool changed = !keep || resetting || rows != visible_ || tiles != tiles_;
    if (changed) {
        if (!resetting) {
            beginResetModel();
        }
        visible_ = std::move(rows);
        tiles_ = std::move(tiles);
        endResetModel();
    } else if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1));
    }
    if (count() != before) {
        emit countChanged();
    }
    if (stack_.size() != depth) {
        emit crumbsChanged();
    }
    if (keep && changed) {
        emit refreshed();
    }
}

constexpr std::int64_t kYear = 31'556'952;  // sekundy

std::int64_t LibraryModel::released(int item) const {
    const std::int64_t at = series_.released(item);
    const auto& year = items_[static_cast<std::size_t>(item)].year;
    return at != 0 ? at
           : year  ? (std::int64_t{*year} - 1970) * kYear
                   : std::numeric_limits<std::int64_t>::max();
}

QString LibraryModel::initial(int row) const {
    const auto at = static_cast<std::size_t>(row);
    std::string title;
    if (at < tiles_.size()) {
        title = tiles_[at].path.back();
    } else {
        const int item = visible_[at - tiles_.size()];
        const auto& game = items_[static_cast<std::size_t>(item)];
        if (inSeries()) {
            return QString::number(released(item) / kYear);
        }
        if (sort_ == QStringLiteral("new") || sort_ == QStringLiteral("old")) {
            return QString::number(game.year.value_or(0));
        }
        title = game.sort_title;
    }
    const QString first = qs(title).normalized(QString::NormalizationForm_KD).left(1).toUpper();
    return !first.isEmpty() && first.front().isLetter() ? first : QStringLiteral("#");
}

int LibraryModel::jump(int row, bool forward) const {
    const int n = count();
    if (row < 0 || row >= n) {
        return row;
    }
    const QString from = initial(row);
    int to = row;
    do {
        to = (to + (forward ? 1 : n - 1)) % n;
    } while (to != row && initial(to) == from);
    if (!forward && to != row) {
        for (const QString group = initial(to); to > 0 && initial(to - 1) == group;) {
            --to;
        }
    }
    return to;
}

QVariantList LibraryModel::groups() const {
    QVariantList out;
    QSet<QString> seen;
    QString last;
    for (int row = 0; row < count(); ++row) {
        const QString label = initial(row);
        if (row > 0 && label == last) {
            continue;
        }
        if (seen.contains(label)) {
            return {};
        }
        seen.insert(label);
        out.append(
            QVariantMap{{QStringLiteral("label"), label == QStringLiteral("0") ? QStringLiteral("?") : label},
                        {QStringLiteral("row"), row}});
        last = label;
    }
    return out;
}

void LibraryModel::sortVisible(std::vector<int>& rows, const QString& series) const {
    if (inSeries() || !only_.isEmpty()) {  // od najstarszej, bez daty na końcu; najpierw ułożone (8-54)
        sortSeries(rows, series);
        return;
    }
    if (sort_ == QStringLiteral("new") || sort_ == QStringLiteral("old")) {
        const bool newest = sort_ == QStringLiteral("new");
        // Bez roku zawsze na końcu; w tym samym roku zostaje kolejność tytułów.
        std::ranges::stable_sort(rows, {}, [&](int i) {
            const auto& year = items_[static_cast<std::size_t>(i)].year;
            return !year ? 10'000 : newest ? -*year : *year;
        });
        return;
    }
    // Największa wartość pierwsza, bez wartości na końcu; przy równych zostaje kolejność tytułów.
    if (const bool recent = sort_ == QStringLiteral("recent"); recent || sort_ == QStringLiteral("time")) {
        std::ranges::stable_sort(rows, std::ranges::greater{},
                                 [&](int i) { return played(i, recent ? 0 : 1); });
    } else if (sort_ == QStringLiteral("size")) {
        std::ranges::stable_sort(rows, std::ranges::greater{},
                                 [&](int i) { return items_[static_cast<std::size_t>(i)].size.value_or(0); });
    }
}

int LibraryModel::pick(const GroupTree::Tile& tile, const std::function<bool(int)>& has) const {
    std::vector<int> games = tile.games;
    sortVisible(games);
    const auto it = std::ranges::find_if(games, has);
    return it != games.end() ? *it : -1;
}

QString title_words(const std::string& title) {
    QString out;
    for (const QChar c : qs(title).toCaseFolded()) {
        out += c.isLetterOrNumber() ? c : u' ';
    }
    out = out.simplified();
    return out.startsWith(QLatin1StringView("the ")) ? out.mid(4) : out;
}

// Ilustracja z paczki, a bez niej ogólna według najczęstszego gatunku gier serii.
QString LibraryModel::seriesPicture(const GroupTree::Tile& tile) const {
    if (const auto it = series_art_.constFind(title_words(tile.path.back())); it != series_art_.cend()) {
        return QStringLiteral("image://es/") + *it;
    }
    std::map<QLatin1StringView, int> votes;
    for (const int g : tile.games) {
        for (const QString& genre : genres_[static_cast<std::size_t>(g)]) {
            if (const auto kind = picture_kind(genre); !kind.isEmpty()) {
                ++votes[kind];
            }
        }
    }
    const auto top = std::ranges::max_element(votes, {}, [](const auto& v) { return v.second; });
    return QStringLiteral("qrc:/emustart/series/%1.jpg")
        .arg(top != votes.end() ? top->first : QLatin1StringView("action"));
}

// 8-9: logo gry o nazwie serii, a bez niej najwcześniejszej gry, która ma tę nazwę w tytule.
QString LibraryModel::seriesLogo(const GroupTree::Tile& tile) const {
    const QString name = title_words(tile.path.back());
    if (name.isEmpty()) {
        return {};
    }
    QString out;
    std::tuple<bool, int, qsizetype> rank;
    for (const int g : tile.games) {
        const api::LibraryItem& item = items_[static_cast<std::size_t>(g)];
        const auto it = logo_.find(item.id);
        if (it == logo_.end()) {
            continue;
        }
        const QString title = title_words(item.title);
        if (!(u' ' + title + u' ').contains(u' ' + name + u' ')) {
            continue;
        }
        const std::tuple mine{title != name, item.year.value_or(10'000), title.size()};
        if (out.isEmpty() || mine < rank) {
            rank = mine;
            out = QStringLiteral("image://es/") + qs(it->second);
        }
    }
    return out;
}

QVariant LibraryModel::tileData(const GroupTree::Tile& tile, int role) const {
    switch (role) {
        case Qt::DisplayRole:
        case TitleRole:
            return qs(tile.path.back());
        case SystemRole:
            return games_text(tile.games.size());
        case GroupRole:
            return true;
        case WideRole:
            return inSeries();
        case CoverRole: {
            if (inSeries()) {
                return seriesPicture(tile);
            }
            const int i = pick(
                tile, [&](int g) { return items_[static_cast<std::size_t>(g)].cover_sha256.has_value(); });
            return i >= 0
                       ? QStringLiteral("image://es/") + qs(*items_[static_cast<std::size_t>(i)].cover_sha256)
                       : QStringLiteral("qrc:/emustart/menu/collections.png");
        }
        case HeroRole: {
            const int i =
                pick(tile, [&](int g) { return hero_.contains(items_[static_cast<std::size_t>(g)].id); });
            return i >= 0
                       ? QStringLiteral("image://es/") + qs(hero_.at(items_[static_cast<std::size_t>(i)].id))
                       : QString();
        }
        case GameIdRole:
        case SourceRole:
        case PlatformLogoRole:
            return QString();
        case LogoRole:
            return inSeries() ? seriesLogo(tile) : QString();
        default:
            return {};
    }
}

std::array<std::pair<QString, QString*>, 6> LibraryModel::facets() {
    return {{{QStringLiteral("genre"), &genre_},
             {QStringLiteral("decade"), &decade_},
             {QStringLiteral("players"), &players_},
             {QStringLiteral("region"), &region_},
             {QStringLiteral("developer"), &developer_},
             {QStringLiteral("platform"), &platform_}}};
}

void LibraryModel::loadFacets() {
    const QJsonObject view = saved_.value(filter_).toObject();
    for (const auto& [name, field] : facets()) {
        *field = view.value(name).toString();
    }
}

void LibraryModel::keepFacets() {
    QJsonObject view;
    for (const auto& [name, field] : facets()) {
        if (!field->isEmpty()) {
            view.insert(name, *field);
        }
    }
    if (view.isEmpty()) {
        saved_.remove(filter_);
    } else {
        saved_.insert(filter_, view);
    }
    rebuild();
    emit catalogChanged();
    emit filtersChanged();
    emit filtersEdited(saved_.isEmpty()
                           ? QString()
                           : QString::fromUtf8(QJsonDocument(saved_).toJson(QJsonDocument::Compact)));
}

void LibraryModel::setFilters(const QString& json) {
    const QJsonObject all = QJsonDocument::fromJson(json.toUtf8()).object();
    if (all != saved_) {
        const bool here = all.value(filter_) != saved_.value(filter_);
        saved_ = all;
        if (here) {
            loadFacets();
            rebuild();
            emit catalogChanged();
            emit filtersChanged();
        } else {
            emit catalogChanged();
        }
    }
}

void LibraryModel::setFacet(QString& field, const QString& value) {
    if (field != value) {
        field = value;
        keepFacets();
    }
}

void LibraryModel::clearFilters() {
    if (activeFilters() > 0) {
        for (const auto& [name, field] : facets()) {
            field->clear();
        }
        keepFacets();
    }
}

qint64 LibraryModel::played(int item, int what) const {
    return played_.value(qs(items_[static_cast<std::size_t>(item)].id)).toList().value(what).toLongLong();
}

void LibraryModel::setPlayed(QVariantMap played) {
    if (played != played_) {
        played_ = std::move(played);
        if (sort_ == QStringLiteral("recent") || sort_ == QStringLiteral("time") ||
            show_ == QStringLiteral("played") || show_ == QStringLiteral("unplayed")) {
            rebuild(true);
            emit catalogChanged();
        }
    }
}

void LibraryModel::setHiddenFlags(std::uint32_t mask) {
    if (mask != hidden_flags_) {
        hidden_flags_ = mask;
        rebuild();
        emit catalogChanged();
    }
}

void LibraryModel::setSort(const QString& sort) {
    if (sort != sort_) {
        sort_ = sort;
        rebuild();
    }
}

QString LibraryModel::facetLabel(const QString& name, const QString& key) const {
    return name == QStringLiteral("genre")      ? genre_label(key)
           : name == QStringLiteral("decade")   ? key + QStringLiteral("–") + QString::number(key.toInt() + 9)
           : name == QStringLiteral("players")  ? key + QStringLiteral(" i więcej")
           : name == QStringLiteral("region")   ? region_label(key)
           : name == QStringLiteral("platform") ? place_label(key)
                                                : key;
}

QVariantList LibraryModel::facet(const QString& name) const {
    std::map<QString, int> counts;
    const bool platform = name == QStringLiteral("platform");
    if (platform &&
        (filter_.startsWith(QStringLiteral("fam:")) || filter_.startsWith(QStringLiteral("sys:")) ||
         filter_.startsWith(QStringLiteral("src:")))) {
        return {};  // miejsce w menu już wybiera platformę
    }
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (!passes(i, name)) {
            continue;
        }
        if (name == QStringLiteral("genre")) {
            for (const QString& g : genres_[i]) {
                ++counts[g];
            }
        } else if (name == QStringLiteral("decade")) {
            if (const QString d = decade_key(items_[i]); !d.isEmpty()) {
                ++counts[d];
            }
        } else if (platform) {
            ++counts[item_key(items_[i])];
            if (const QString family = family_key(items_[i]); !family.isEmpty()) {
                ++counts[family];
            }
        } else if (name == QStringLiteral("region")) {
            for (const std::string& r : items_[i].regions) {
                ++counts[qs(r)];
            }
        } else if (name == QStringLiteral("developer")) {
            if (items_[i].developer) {
                ++counts[qs(*items_[i].developer)];
            }
        } else {
            for (const int n : {2, 3, 4}) {
                if (items_[i].players.value_or(0) >= n) {
                    ++counts[QString::number(n)];
                }
            }
        }
    }
    std::vector<QVariantMap> rows;
    rows.reserve(counts.size());
    for (const auto& [key, n] : counts) {
        rows.push_back({{QStringLiteral("key"), key},
                        {QStringLiteral("label"), facetLabel(name, key)},
                        {QStringLiteral("games"), n}});
    }
    const auto text = [](const QVariantMap& m) { return m.value(QStringLiteral("label")).toString(); };
    const auto games = [](const QVariantMap& m) { return m.value(QStringLiteral("games")).toInt(); };
    if (name == QStringLiteral("developer")) {  // tysiące nazw: najpierw ci, od których jest najwięcej gier
        std::ranges::stable_sort(rows, std::ranges::greater{}, games);
    } else if (name == QStringLiteral("genre") || name == QStringLiteral("region")) {
        std::ranges::sort(rows, [&](const QVariantMap& a, const QVariantMap& b) {
            return QString::localeAwareCompare(text(a), text(b)) < 0;
        });
    }
    return {rows.begin(), rows.end()};
}

int LibraryModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= count()) {
        return {};
    }
    const auto row = static_cast<std::size_t>(index.row());
    if (row < tiles_.size()) {
        return tileData(tiles_[row], role);
    }
    const api::LibraryItem& g = items_[static_cast<std::size_t>(visible_[row - tiles_.size()])];
    switch (role) {
        case GameIdRole:
            return qs(g.id);
        case Qt::DisplayRole:
        case TitleRole:
            return qs(g.title);
        case SystemRole:
            return g.system_id ? qs(*g.system_id).toUpper() : source_label(g.source);
        case SourceRole:
            return qs(std::string(api::to_string(g.source)));
        case PlatformLogoRole:
            return SourcesModel::logoUrl(platform_logos_.value(g.system_id ? system_key(g) : source_key(g)));
        case GroupRole:
        case WideRole:
            return false;
        case StatusRole:
            return installed_.contains(qs(g.id))    ? QStringLiteral("ready")
                   : unfinished_.contains(qs(g.id)) ? QStringLiteral("paused")
                                                    : QString();
        case YearRole:
            return g.year ? QVariant(*g.year) : QVariant();
        case CoverRole:  // `cover_sha256` = okładka zapisana lokalnie (ClientCore), pusty = tytuł zamiast
                         // obrazu
            return g.cover_sha256 ? QStringLiteral("image://es/") + qs(*g.cover_sha256) : QString();
        case HeroRole:
        case LogoRole: {
            const auto& art = role == HeroRole ? hero_ : logo_;
            const auto it = art.find(g.id);
            return it != art.end() ? QStringLiteral("image://es/") + qs(it->second) : QString();
        }
        default:
            return {};
    }
}

QHash<int, QByteArray> LibraryModel::roleNames() const {
    return {{GameIdRole, "gameId"}, {TitleRole, "title"},   {SystemRole, "system"},
            {SourceRole, "source"}, {YearRole, "year"},     {CoverRole, "cover"},
            {HeroRole, "hero"},     {LogoRole, "logo"},     {GroupRole, "group"},
            {WideRole, "wide"},     {StatusRole, "status"}, {PlatformLogoRole, "platformLogo"}};
}

void LibraryModel::setArt(std::map<std::string, std::string> hero, std::map<std::string, std::string> logo) {
    hero_ = std::move(hero);
    logo_ = std::move(logo);
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {HeroRole, LogoRole});
    }
}

void LibraryModel::setPlatformLogos(QHash<QString, QString> logos) {
    platform_logos_ = std::move(logos);
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {PlatformLogoRole});
    }
}

void LibraryModel::setSeriesArt(QHash<QString, QString> art) {
    series_art_ = std::move(art);
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {CoverRole});
    }
}

void LibraryModel::setFilter(const QString& filter) {
    if (filter == filter_) {
        return;
    }
    filter_ = filter;
    const bool inside = !stack_.empty();
    stack_.clear();
    const int before = activeFilters();
    loadFacets();
    emit filterChanged();
    rebuild();
    if (before > 0 || activeFilters() > 0) {
        emit filtersChanged();
    }
    if (inside) {
        emit crumbsChanged();
    }
}

void LibraryModel::setShow(const QString& show) {
    if (show != show_) {
        show_ = show;
        rebuild();
        emit catalogChanged();
    }
}

void LibraryModel::setInstalled(QSet<QString> ids) {
    if (ids != installed_) {
        installed_ = std::move(ids);
        if (show_ == QStringLiteral("installed") || show_ == QStringLiteral("missing")) {
            rebuild(true);
            emit catalogChanged();
        } else {
            statusChanged();
        }
    }
}

void LibraryModel::setUnfinished(QSet<QString> ids) {
    if (ids != unfinished_) {
        unfinished_ = std::move(ids);
        statusChanged();
    }
}

void LibraryModel::statusChanged() {
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {StatusRole});
    }
}

void LibraryModel::setHidden(QSet<QString> keys) {
    if (keys != hidden_) {
        hidden_ = std::move(keys);
        rebuild(true);
        emit catalogChanged();
    }
}

void LibraryModel::setSearch(const QString& search) {
    if (search == search_) {
        return;
    }
    search_ = search;
    emit searchChanged();
    rebuild();
    emit catalogChanged();
}

QString LibraryModel::keyAt(int row) const {
    if (row < 0 || row >= count()) {
        return {};
    }
    const auto at = static_cast<std::size_t>(row);
    return at < tiles_.size() ? QStringLiteral("grp:") + qs(tiles_[at].path.back())
                              : qs(items_[static_cast<std::size_t>(visible_[at - tiles_.size()])].id);
}

int LibraryModel::rowOf(const QString& key) const {
    if (key.startsWith(QStringLiteral("grp:"))) {
        const std::string name = key.sliced(4).toStdString();
        const auto tile =
            std::ranges::find_if(tiles_, [&](const GroupTree::Tile& t) { return t.path.back() == name; });
        return tile != tiles_.end() ? static_cast<int>(tile - tiles_.begin()) : -1;
    }
    const std::string id = key.toStdString();
    const auto it = std::ranges::find(
        visible_, id, [&](int i) -> const std::string& { return items_[static_cast<std::size_t>(i)].id; });
    return it != visible_.end() ? static_cast<int>(it - visible_.begin()) + static_cast<int>(tiles_.size())
                                : -1;
}

QVariantMap LibraryModel::get(int row) const {
    QVariantMap out;
    const QModelIndex i = index(row);
    for (const auto& [role, name] : roleNames().asKeyValueRange()) {
        out.insert(QString::fromLatin1(name), data(i, role));
    }
    return out;
}

SourcesModel::SourcesModel(QObject* parent) : QAbstractListModel(parent) {}

void SourcesModel::rebuild(const std::vector<api::LibraryItem>& items, const QSet<QString>& hidden,
                           std::uint32_t hidden_flags, int series, int collections) {
    int shown = 0;
    std::map<QString, int> sources;
    std::map<QString, int> systems;  // posortowane po kluczu = po nazwie systemu
    std::map<QString, int> families;
    for (const api::LibraryItem& g : items) {
        if (hidden.contains(item_key(g)) || has_flag(g, hidden_flags)) {
            continue;
        }
        ++shown;
        ++families[family_key(g)];
        if (g.system_id) {
            ++systems[system_key(g)];
        } else {
            ++sources[source_key(g)];
        }
    }
    std::vector<Entry> next;
    next.push_back({QString(), QStringLiteral("Wszystkie"), shown});
    if (series > 0) {
        next.push_back({kSeriesKey, QStringLiteral("Serie"), series});
    }
    if (collections > 0) {
        next.push_back({kCollectionsKey, QStringLiteral("Kolekcje"), collections});
    }
    for (const auto& [key, label] : {std::pair{QStringLiteral("fam:pc"), QStringLiteral("PC")},
                                     std::pair{QStringLiteral("fam:console"), QStringLiteral("Konsole")},
                                     std::pair{QStringLiteral("fam:computer"), QStringLiteral("Komputery")},
                                     std::pair{QStringLiteral("fam:arcade"), QStringLiteral("Arcade")}}) {
        if (const auto it = families.find(key); it != families.end()) {
            next.push_back({key, label, it->second});
        }
    }
    for (const api::GameSource s : {api::GameSource::gog, api::GameSource::steam, api::GameSource::emu}) {
        const QString key = QStringLiteral("src:") + qs(std::string(api::to_string(s)));
        if (const auto it = sources.find(key); it != sources.end()) {
            next.push_back({key, source_label(s), it->second});
        }
    }
    for (const auto& [key, n] : systems) {
        next.push_back({key, key.mid(4).toUpper(), n});
    }
    replace(std::move(next));
}

void SourcesModel::replace(std::vector<Entry> next) {
    if (std::ranges::equal(next, entries_, {}, &Entry::key, &Entry::key)) {
        if (next != entries_) {
            entries_ = std::move(next);
            emit dataChanged(index(0), index(count() - 1));
        }
        return;
    }
    beginResetModel();
    entries_ = std::move(next);
    endResetModel();
    emit countChanged();
}

void SourcesModel::setLogos(QHash<QString, QString> logos) {
    logos_ = std::move(logos);
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {LogoRole});
    }
}

int SourcesModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

// Własne loga pozycji menu (8-87): `pc`, a w środku kategorii `pc-all`.
QString SourcesModel::picture(const Entry& e) {
    const auto at = e.key.indexOf(QStringLiteral("fam:"));
    const QString family = at < 0 ? QString() : e.key.sliced(at + 4);
    const QString kind = e.key == kFavorites        ? QStringLiteral("favorites")
                         : e.key == kSeriesKey      ? QStringLiteral("series")
                         : e.key == kCollectionsKey ? QStringLiteral("collections")
                         : e.label.startsWith(kAll) ? QStringLiteral("all")
                                                    : QString();
    if (family.isEmpty() && kind.isEmpty()) {
        return {};
    }
    return QStringLiteral("qrc:/emustart/menu/%1.png")
        .arg(family.isEmpty() || kind.isEmpty() ? family + kind : family + u'-' + kind);
}

QVariant SourcesModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= count()) {
        return {};
    }
    const Entry& e = entries_[static_cast<std::size_t>(index.row())];
    switch (role) {
        case KeyRole:
            return e.key;
        case Qt::DisplayRole:
        case LabelRole:
            return e.label;
        case CountRole:
            return e.count;
        case LogoRole: {
            const QString logo = this->logo(e.key);
            return logo.isEmpty() ? picture(e) : logo;
        }
        default:
            return {};
    }
}

QString SourcesModel::logoUrl(const QString& logo) {
    return logo.isEmpty()        ? QString()
           : logo.contains(u'.') ? QUrl::fromLocalFile(logo).toString()   // plik gracza
                                 : QStringLiteral("image://es/") + logo;  // SHA-256 w lokalnej kopii
}

QHash<int, QByteArray> SourcesModel::roleNames() const {
    return {{KeyRole, "key"}, {LabelRole, "label"}, {CountRole, "games"}, {LogoRole, "logo"}};
}

QString SourcesModel::keyAt(int row) const {
    return row >= 0 && row < count() ? entries_[static_cast<std::size_t>(row)].key : QString();
}

int SourcesModel::gamesAt(int row) const {
    return row >= 0 && row < count() ? entries_[static_cast<std::size_t>(row)].count : 0;
}

QString SourcesModel::labelAt(int row) const {
    return row >= 0 && row < count() ? entries_[static_cast<std::size_t>(row)].label : QString();
}

int SourcesModel::rowOf(const QString& key) const {
    const auto it = std::ranges::find(entries_, key, &Entry::key);
    return it == entries_.end() ? -1 : static_cast<int>(it - entries_.begin());
}

LibraryNavigation::LibraryNavigation(LibraryModel& library, SourcesModel& sources)
    : library_(library), sources_(sources) {
    connect(&library_, &LibraryModel::catalogChanged, this, &LibraryNavigation::refresh);
    connect(&library_, &LibraryModel::grouped, this, &LibraryNavigation::refresh);
    connect(&library_, &LibraryModel::filterChanged, this, &LibraryNavigation::followFilter);
    connect(&sources_, &SourcesModel::dataChanged, this,
            [this] { emit dataChanged(index(0), index(count() - 1), {LogoRole}); });
    refresh();
}

QVariant LibraryNavigation::data(const QModelIndex& idx, int role) const {
    if (role == ChildRole) {
        return tree_ && idx.isValid() && labelIn(root_, keyAt(idx.row())).isEmpty();
    }
    // Pierwsza pozycja kategorii ma klucz kategorii, ale własne logo „Wszystkie”.
    if (role == LogoRole && !labelAt(idx.row()).startsWith(kAll)) {
        const auto row = sources_.rowOf(keyAt(idx.row()));
        if (row >= 0) {
            return sources_.data(sources_.index(row), role);
        }
    }
    return SourcesModel::data(idx, role);
}

void LibraryNavigation::refresh() {
    // Jeden przebieg po grach; dla każdego klucza stosujemy jego zapamiętane filtry.
    QHash<QString, LibraryModel::Facets> facets;
    for (auto it = library_.saved_.constBegin(); it != library_.saved_.constEnd(); ++it) {
        const auto obj = it.value().toObject();
        facets.insert(it.key(), LibraryModel::Facets{obj[QStringLiteral("genre")].toString(),
                                                     obj[QStringLiteral("decade")].toString(),
                                                     obj[QStringLiteral("players")].toString(),
                                                     obj[QStringLiteral("region")].toString(),
                                                     obj[QStringLiteral("developer")].toString(),
                                                     obj[QStringLiteral("platform")].toString()});
    }
    const QString pc = QStringLiteral("fam:pc");
    const QString arcade = QStringLiteral("fam:arcade");
    const QString console = QStringLiteral("fam:console");
    const QString computer = QStringLiteral("fam:computer");
    const QString all;
    std::map<QString, QString> systems;
    QHash<QString, int> counts;
    for (std::size_t i = 0; i < library_.items_.size(); ++i) {
        const auto& g = library_.items_[i];
        const auto key = item_key(g);
        if (library_.hidden_.contains(key) || has_flag(g, library_.hidden_flags_)) {
            continue;
        }
        const auto family = family_key(g);
        if (family == console || family == computer) {
            systems.emplace(key, family);
        }
        const bool shown = library_.shown(g);
        const auto add = [&](const QString& id) {
            if (shown && library_.matches(i, facets.value(id))) {
                ++counts[id];
            }
        };
        add(all);
        add(key);
        if (!family.isEmpty()) {
            add(family);
        }
        if (library_.collections_by_game_.value(qs(g.id)).contains(kFavoriteName)) {
            add(QString(kFavorites));
        }
    }
    const auto needle = library_.search_.trimmed();
    const auto tiles = [&](const QString& key, const GroupTree& tree) {
        const auto filters = facets.value(key);
        const auto level = tree.level(
            {}, {.shown =
                     [&](int row) {
                         const auto i = static_cast<std::size_t>(row);
                         return library_.shown(library_.items_[i]) &&
                                library_.matches(i, filters, QStringLiteral("search"));
                     },
                 .found =
                     [&](int row) {
                         return needle.isEmpty() ||
                                library_.titled(library_.items_[static_cast<std::size_t>(row)], needle);
                     },
                 .named =
                     [&](const std::string& name) {
                         return !needle.isEmpty() && qs(name).contains(needle, Qt::CaseInsensitive);
                     }});
        return static_cast<int>(std::ranges::count_if(level.tiles, [&](const auto& tile) {
            return key != kSeriesKey || !library_.seriesHidden(tile);
        }));
    };
    root_ = {{all, QStringLiteral("Wszystkie gry"), counts.value(all)},
             {kSeriesKey, QStringLiteral("Serie"), tiles(kSeriesKey, library_.series_)},
             {kCollectionsKey, QStringLiteral("Kolekcje"), tiles(kCollectionsKey, library_.collections_)},
             {kFavorites, QStringLiteral("Ulubione"), counts.value(kFavorites)}};
    children_.clear();
    for (const auto& [family, whole] : {std::pair{pc, QStringLiteral("Wszystkie gry PC")},
                                        std::pair{console, QStringLiteral("Wszystkie konsole")},
                                        std::pair{computer, QStringLiteral("Wszystkie komputery")},
                                        std::pair{arcade, QStringLiteral("Wszystkie automaty")}}) {
        root_.push_back({family, place_label(family), counts.value(family)});
        children_[family] = {{family, whole, counts.value(family)}};
    }
    const auto platform = [&](const QString& family, const QString& key) {
        if (!library_.hidden_.contains(key)) {
            children_[family].push_back({key, place_label(key), counts.value(key)});
        }
    };
    platform(pc, QStringLiteral("src:steam"));
    platform(pc, QStringLiteral("src:gog"));
    platform(arcade, QStringLiteral("sys:fbneo"));
    platform(arcade, QStringLiteral("sys:mame"));
    for (const auto& [key, family] : systems) {
        platform(family, key);
    }
    display();
}

QHash<int, QByteArray> LibraryNavigation::roleNames() const {
    auto names = SourcesModel::roleNames();
    names.insert(ChildRole, "child");
    return names;
}

QString LibraryNavigation::labelIn(const std::vector<Entry>& list, const QString& key) {
    const auto it = std::ranges::find(list, key, &Entry::key);
    return it == list.end() ? QString() : it->label;
}

QString LibraryNavigation::categoryOf(const QString& key) const {
    for (auto it = children_.constBegin(); it != children_.constEnd(); ++it) {
        if (!labelIn(it.value(), key).isEmpty()) {
            return it.key();
        }
    }
    return {};
}

QString LibraryNavigation::heading() const {
    return category_.isEmpty() ? QStringLiteral("Biblioteka") : labelIn(root_, category_);
}

QString LibraryNavigation::place() const {
    const QString key = library_.filter();
    QString top = labelIn(root_, key);
    if (!top.isEmpty()) {
        return top;
    }
    const QString category = categoryOf(key);
    return category.isEmpty()
               ? QString()
               : labelIn(root_, category) + QStringLiteral(" › ") + labelIn(children_.value(category), key);
}

void LibraryNavigation::setTree(bool tree) {
    tree_ = tree;
    if (depth_ < 2) {  // TV zaczyna od menu
        depth_ = 0;
        category_.clear();
    }
    if (tree_ || depth_ == 2) {
        followFilter();
    } else {
        display();
    }
}

void LibraryNavigation::display() {
    std::vector<Entry> list = category_.isEmpty() || tree_ ? root_ : children_.value(category_);
    if (tree_ && !category_.isEmpty()) {
        const auto& inside = children_.constFind(category_).value();
        list.insert(std::ranges::find(list, category_, &Entry::key) + 1, inside.begin() + 1, inside.end());
    }
    replace(std::move(list));
    if (rowOf(selected_) < 0) {  // ukryta platforma: cała jej kategoria
        selected_ = category_;
        if (depth() == 2) {
            library_.setFilter(selected_);
        }
    }
    emit moved();
}

void LibraryNavigation::followFilter() {
    if (depth() != 2) {
        return;
    }
    const QString key = library_.filter();
    const QString category = categoryOf(key);
    if (category.isEmpty() && labelIn(root_, key).isEmpty()) {
        return;
    }
    if (tree_ || rowOf(key) < 0) {
        category_ = category;
    }
    selected_ = key;
    display();
}

void LibraryNavigation::highlight(int row) {
    if (depth() < 2 && row >= 0 && row < count() && selected_ != keyAt(row)) {
        selected_ = keyAt(row);
        emit moved();
    }
}

void LibraryNavigation::choose(int row) {
    if (row < 0 || row >= count()) {
        return;
    }
    selected_ = keyAt(row);
    if (depth() == 0 && children_.contains(selected_)) {
        category_ = selected_;
        depth_ = 1;
        display();
        return;
    }
    depth_ = 2;
    if (library_.filter() == selected_) {
        display();
    } else {
        library_.setFilter(selected_);  // resztę robi `followFilter`
    }
}

bool LibraryNavigation::back() {
    if (depth_ == 0 || tree_) {
        return false;
    }
    if (depth_ == 2 && !category_.isEmpty()) {
        depth_ = 1;
    } else {
        depth_ = 0;
        if (!category_.isEmpty()) {
            selected_ = std::exchange(category_, {});
        }
    }
    display();
    return true;
}

void LibraryNavigation::reset() {
    showAll();
    library_.setSearch({});
    depth_ = 0;
    emit moved();
}

void LibraryNavigation::showAll() {
    category_.clear();
    selected_.clear();
    depth_ = 2;
    library_.setFilter({});
    display();
}

}  // namespace es::ui
