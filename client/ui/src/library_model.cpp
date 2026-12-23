#include "es/ui/library_model.hpp"

#include <QUrl>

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

}  // namespace

LibraryModel::LibraryModel(QObject* parent) : QAbstractListModel(parent) {}

void LibraryModel::setItems(std::vector<api::LibraryItem> items) {
    beginResetModel();
    items_ = std::move(items);
    visible_.clear();
    endResetModel();
    rebuild();
}

void LibraryModel::rebuild() {
    const int before = count();
    beginResetModel();
    visible_.clear();
    const QString needle = search_.trimmed();
    for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
        const api::LibraryItem& g = items_[static_cast<std::size_t>(i)];
        if (hidden_.contains(item_key(g)) ||
            (show_ == QStringLiteral("installed") && !installed_.contains(qs(g.id))) ||
            (show_ == QStringLiteral("missing") && installed_.contains(qs(g.id)))) {
            continue;
        }
        if (!filter_.isEmpty() && filter_ != source_key(g) && filter_ != system_key(g)) {
            continue;
        }
        if (!needle.isEmpty() && !qs(g.title).contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        visible_.push_back(i);
    }
    endResetModel();
    if (count() != before) {
        emit countChanged();
    }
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

void SourcesModel::rebuild(const std::vector<api::LibraryItem>& items, const QSet<QString>& hidden) {
    int shown = 0;
    std::map<QString, int> sources;
    std::map<QString, int> systems;  // posortowane po kluczu = po nazwie systemu
    for (const api::LibraryItem& g : items) {
        if (hidden.contains(item_key(g))) {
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
                return QString();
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
