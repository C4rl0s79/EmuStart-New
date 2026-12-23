#pragma once

// Modele biblioteki dla QML (SPECIFICATION §11–12): jedna lista gier w pamięci, filtr i wyszukiwanie na
// indeksach (bez kopiowania wierszy), panel źródeł i systemów z liczbą gier. Ten sam model dla pulpitu i TV.

#include "es/api/dto.hpp"

#include <QAbstractListModel>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace es::ui {

class LibraryModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("dostępny przez AppState.library")
    // "" = wszystkie; "src:gog", "src:steam"; "sys:<system_id>".
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // Filtry gracza (6b-20): klucze z `facet()`, "" = bez filtra. `activeFilters` = ile z nich jest
    // ustawionych.
    Q_PROPERTY(QString genre READ genre WRITE setGenre NOTIFY filtersChanged)
    Q_PROPERTY(QString decade READ decade WRITE setDecade NOTIFY filtersChanged)
    Q_PROPERTY(QString players READ players WRITE setPlayers NOTIFY filtersChanged)
    Q_PROPERTY(int activeFilters READ activeFilters NOTIFY filtersChanged)

public:
    enum Role {
        GameIdRole = Qt::UserRole + 1,
        TitleRole,
        SystemRole,
        SourceRole,
        YearRole,
        CoverRole,
        HeroRole,
        LogoRole
    };

    explicit LibraryModel(QObject* parent = nullptr);

    void setItems(std::vector<api::LibraryItem> items);
    // Tło (hero) i logo: game_id → sha256 (hex) z lokalnej kopii.
    void setArt(std::map<std::string, std::string> hero, std::map<std::string, std::string> logo);
    [[nodiscard]] const std::vector<api::LibraryItem>& items() const noexcept { return items_; }

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QString filter() const { return filter_; }
    void setFilter(const QString& filter);
    // Ustawienia gracza (6b-18): „all”, „installed”, „missing” i ukryte systemy (klucze jak w `filter`).
    void setShow(const QString& show);
    void setInstalled(QSet<QString> ids);
    void setHidden(QSet<QString> keys);
    void setHiddenFlags(std::uint32_t mask);  // `GameFlag`: gra z którymś z nich znika z listy
    void setSort(const QString& sort);        // „title”, „new”, „old”
    [[nodiscard]] QString genre() const { return genre_; }
    void setGenre(const QString& v) { setFacet(genre_, v); }
    [[nodiscard]] QString decade() const { return decade_; }
    void setDecade(const QString& v) { setFacet(decade_, v); }
    [[nodiscard]] QString players() const { return players_; }
    void setPlayers(const QString& v) { setFacet(players_, v); }
    [[nodiscard]] int activeFilters() const {
        return int{!genre_.isEmpty()} + int{!decade_.isEmpty()} + int{!players_.isEmpty()};
    }
    Q_INVOKABLE void clearFilters();
    // Wartości filtra „genre”, „decade”, „players” wśród gier, które przechodzą pozostałe: {key, label,
    // games}.
    Q_INVOKABLE [[nodiscard]] QVariantList facet(const QString& name) const;
    Q_INVOKABLE [[nodiscard]] QString facetLabel(const QString& name, const QString& key) const;
    [[nodiscard]] QString search() const { return search_; }
    void setSearch(const QString& search);
    [[nodiscard]] int count() const { return static_cast<int>(visible_.size()); }

    // Wiersz gry o `game_id` w bieżącym widoku; -1 = niewidoczna.
    Q_INVOKABLE [[nodiscard]] int rowOf(const QString& gameId) const;
    // Dane wiersza jako mapa (szczegóły gry).
    Q_INVOKABLE [[nodiscard]] QVariantMap get(int row) const;

signals:
    void filterChanged();
    void searchChanged();
    void countChanged();
    void filtersChanged();

private:
    void rebuild();
    void setFacet(QString& field, const QString& value);
    // `skip` = filtr, którego wartości właśnie są liczone.
    [[nodiscard]] bool passes(std::size_t i, const QString& skip = {}) const;

    std::vector<api::LibraryItem> items_;
    std::vector<QStringList> genres_;  // klucze gatunków, równolegle do `items_`
    std::map<std::string, std::string> hero_;
    std::map<std::string, std::string> logo_;
    std::vector<int> visible_;
    QString filter_;
    QString show_;
    QSet<QString> installed_;
    QSet<QString> hidden_;
    std::uint32_t hidden_flags_ = 0;
    QString sort_;
    QString genre_;
    QString decade_;
    QString players_;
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
                 std::uint32_t hidden_flags = 0);
    // Klucz pozycji → SHA-256 pliku logo (z „/kolor”) albo ścieżka własnego pliku gracza; brak wpisu = nazwa.
    void setLogos(QHash<QString, QString> logos);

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

private:
    struct Entry {
        QString key;
        QString label;
        int count = 0;
    };
    std::vector<Entry> entries_;
    QHash<QString, QString> logos_;
};

}  // namespace es::ui
