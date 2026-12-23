#include "es/ui/library_model.hpp"

#include <QUrl>

#include <algorithm>
#include <array>
#include <map>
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

QString decade_key(const api::LibraryItem& g) {
    return g.year ? QString::number(*g.year / 10 * 10) : QString();
}

}  // namespace

LibraryModel::LibraryModel(QObject* parent) : QAbstractListModel(parent) {}

void LibraryModel::setItems(std::vector<api::LibraryItem> items) {
    beginResetModel();
    items_ = std::move(items);
    genres_.assign(items_.size(), {});
    for (std::size_t i = 0; i < items_.size(); ++i) {
        for (const std::string& g : items_[i].genres) {
            if (const QString key = genre_key(g); !genres_[i].contains(key)) {
                genres_[i].append(key);
            }
        }
    }
    visible_.clear();
    endResetModel();
    rebuild();
}

bool LibraryModel::passes(std::size_t i, const QString& skip) const {
    const api::LibraryItem& g = items_[i];
    if (hidden_.contains(item_key(g)) || has_flag(g, hidden_flags_) ||
        (show_ == QStringLiteral("installed") && !installed_.contains(qs(g.id))) ||
        (show_ == QStringLiteral("missing") && installed_.contains(qs(g.id)))) {
        return false;
    }
    if (!filter_.isEmpty() && filter_ != source_key(g) && filter_ != system_key(g)) {
        return false;
    }
    if (!genre_.isEmpty() && skip != QStringLiteral("genre") && !genres_[i].contains(genre_)) {
        return false;
    }
    if (!decade_.isEmpty() && skip != QStringLiteral("decade") && decade_ != decade_key(g)) {
        return false;
    }
    if (!players_.isEmpty() && skip != QStringLiteral("players") &&
        g.players.value_or(0) < players_.toInt()) {
        return false;
    }
    const QString needle = search_.trimmed();
    return needle.isEmpty() || qs(g.title).contains(needle, Qt::CaseInsensitive);
}

void LibraryModel::rebuild() {
    const int before = count();
    beginResetModel();
    visible_.clear();
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (passes(i)) {
            visible_.push_back(static_cast<int>(i));
        }
    }
    if (sort_ == QStringLiteral("new") || sort_ == QStringLiteral("old")) {
        const bool newest = sort_ == QStringLiteral("new");
        // Bez roku zawsze na końcu; w tym samym roku zostaje kolejność tytułów.
        std::ranges::stable_sort(visible_, {}, [&](int i) {
            const auto& year = items_[static_cast<std::size_t>(i)].year;
            return !year ? 10'000 : newest ? -*year : *year;
        });
    }
    endResetModel();
    if (count() != before) {
        emit countChanged();
    }
}

void LibraryModel::setFacet(QString& field, const QString& value) {
    if (field != value) {
        field = value;
        rebuild();
        emit filtersChanged();
    }
}

void LibraryModel::clearFilters() {
    if (activeFilters() > 0) {
        genre_.clear();
        decade_.clear();
        players_.clear();
        rebuild();
        emit filtersChanged();
    }
}

void LibraryModel::setHiddenFlags(std::uint32_t mask) {
    if (mask != hidden_flags_) {
        hidden_flags_ = mask;
        rebuild();
    }
}

void LibraryModel::setSort(const QString& sort) {
    if (sort != sort_) {
        sort_ = sort;
        rebuild();
    }
}

QString LibraryModel::facetLabel(const QString& name, const QString& key) const {
    return name == QStringLiteral("genre")    ? genre_label(key)
           : name == QStringLiteral("decade") ? key + QStringLiteral("–") + QString::number(key.toInt() + 9)
                                              : key + QStringLiteral(" i więcej");
}

QVariantList LibraryModel::facet(const QString& name) const {
    std::map<QString, int> counts;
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
    if (name == QStringLiteral("genre")) {
        std::ranges::sort(rows, [](const QVariantMap& a, const QVariantMap& b) {
            return QString::localeAwareCompare(a.value(QStringLiteral("label")).toString(),
                                               b.value(QStringLiteral("label")).toString()) < 0;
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
    const api::LibraryItem& g =
        items_[static_cast<std::size_t>(visible_[static_cast<std::size_t>(index.row())])];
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
    return {{GameIdRole, "gameId"}, {TitleRole, "title"}, {SystemRole, "system"}, {SourceRole, "source"},
            {YearRole, "year"},     {CoverRole, "cover"}, {HeroRole, "hero"},     {LogoRole, "logo"}};
}

void LibraryModel::setArt(std::map<std::string, std::string> hero, std::map<std::string, std::string> logo) {
    hero_ = std::move(hero);
    logo_ = std::move(logo);
    if (count() > 0) {
        emit dataChanged(index(0), index(count() - 1), {HeroRole, LogoRole});
    }
}

void LibraryModel::setFilter(const QString& filter) {
    if (filter == filter_) {
        return;
    }
    filter_ = filter;
    emit filterChanged();
    rebuild();
}

void LibraryModel::setShow(const QString& show) {
    if (show != show_) {
        show_ = show;
        rebuild();
    }
}

void LibraryModel::setInstalled(QSet<QString> ids) {
    if (ids != installed_) {
        installed_ = std::move(ids);
        if (show_ == QStringLiteral("installed") || show_ == QStringLiteral("missing")) {
            rebuild();
        }
    }
}

void LibraryModel::setHidden(QSet<QString> keys) {
    if (keys != hidden_) {
        hidden_ = std::move(keys);
        rebuild();
    }
}

void LibraryModel::setSearch(const QString& search) {
    if (search == search_) {
        return;
    }
    search_ = search;
    emit searchChanged();
    rebuild();
}

int LibraryModel::rowOf(const QString& gameId) const {
    for (int r = 0; r < count(); ++r) {
        if (items_[static_cast<std::size_t>(visible_[static_cast<std::size_t>(r)])].id ==
            gameId.toStdString()) {
            return r;
        }
    }
    return -1;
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
                           std::uint32_t hidden_flags) {
    int shown = 0;
    std::map<QString, int> sources;
    std::map<QString, int> systems;  // posortowane po kluczu = po nazwie systemu
    for (const api::LibraryItem& g : items) {
        if (hidden.contains(item_key(g)) || has_flag(g, hidden_flags)) {
            continue;
        }
        ++shown;
        if (g.system_id) {
            ++systems[system_key(g)];
        } else {
            ++sources[source_key(g)];
        }
    }
    beginResetModel();
    entries_.clear();
    entries_.push_back({QString(), QStringLiteral("Wszystkie"), shown});
    for (const api::GameSource s : {api::GameSource::gog, api::GameSource::steam, api::GameSource::emu}) {
        const QString key = QStringLiteral("src:") + qs(std::string(api::to_string(s)));
        if (const auto it = sources.find(key); it != sources.end()) {
            entries_.push_back({key, source_label(s), it->second});
        }
    }
    for (const auto& [key, n] : systems) {
        entries_.push_back({key, key.mid(4).toUpper(), n});
    }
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
            const QString logo = logos_.value(e.key);
            if (logo.isEmpty()) {
                // Własne ilustracje (7-7k): „Wszystkie” i GOG nie mają logo w zestawach.
                return e.key.isEmpty()                      ? QStringLiteral("qrc:/emustart/platform-all.png")
                       : e.key == QStringLiteral("src:gog") ? QStringLiteral("qrc:/emustart/platform-gog.png")
                                                            : QString();
            }
            const bool own = logo.contains(u'.');  // plik gracza; inaczej SHA-256 w lokalnej kopii
            return own ? QUrl::fromLocalFile(logo).toString() : QStringLiteral("image://es/") + logo;
        }
        default:
            return {};
    }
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

}  // namespace es::ui
