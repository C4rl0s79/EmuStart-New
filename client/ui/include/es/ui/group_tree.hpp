#pragma once

// Drzewo serii albo kolekcji nad listą gier (7-7b): świat → seria → podseria → gry. Bez Qt Quick i bazy.

#include "es/api/dto.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace es::ui {

struct LibraryGroups {
    std::vector<api::GameSeries> series;  // obowiązujące: jeden wpis na grę albo serię
    std::vector<api::CollectionEntry> collections;
};

class GroupTree {
public:
    using Path = std::vector<std::string>;  // nazwy od najwyższego poziomu
    struct Tile {
        Path path;
        std::vector<int> games;  // indeksy gier w całym poddrzewie, rosnąco, bez powtórzeń
        bool operator==(const Tile&) const = default;
    };
    struct Level {
        std::vector<Tile> tiles;
        std::vector<int> games;  // gry bezpośrednio na tym poziomie
    };
    struct Rules {
        std::function<bool(int)> shown;                 // gra przechodzi filtry
        std::function<bool(int)> found;                 // tytuł pasuje do szukania
        std::function<bool(const std::string&)> named;  // nazwa grupy pasuje do szukania
    };

    // Gra bez serii dostaje ją od innych gier (7-25): ten sam tytuł, potem początek tytułu. Nie dotyczy gier
    // ustawionych ręcznie; ręczne serie też nie przechodzą na inne gry. Seria dzieli się na węższe serie i
    // światy swoich gier (7-27).
    void build_series(const std::vector<api::LibraryItem>& items, const std::vector<api::GameSeries>& series);
    void build_collections(const std::vector<api::LibraryItem>& items,
                           const std::vector<api::CollectionEntry>& collections);

    // Grupa z jedną grą, także na kilku platformach (7-22), nie jest osobnym poziomem: gra stoi poziom wyżej
    // (na samej górze jest pomijana).
    // Grupa, w której jest tylko jedna podgrupa, otwiera od razu tę podgrupę. Nie dotyczy kolekcji.
    [[nodiscard]] Level level(const Path& path, const Rules& rules) const;
    [[nodiscard]] bool has(const Path& path) const { return find(path) >= 0; }
    // Wszystkie gry poddrzewa, rosnąco.
    [[nodiscard]] std::vector<int> games(const Path& path) const;
    [[nodiscard]] std::int64_t released(int item) const {
        return released_.empty() ? 0 : released_[static_cast<std::size_t>(item)];
    }

private:
    struct Node {
        std::string name;
        std::map<std::string, int> children;
        std::vector<int> games;
    };
    [[nodiscard]] const Node& at(int node) const { return nodes_[static_cast<std::size_t>(node)]; }
    [[nodiscard]] int find(const Path& path) const;
    void insert(const Path& path, int item);
    void collect(int node, bool all, const Rules& rules, std::vector<int>& out) const;
    [[nodiscard]] Level level_at(int node, const Path& path, bool all, const Rules& rules) const;
    [[nodiscard]] bool one_game(std::vector<int> items) const;
    void drop_unproven(int node, const std::vector<bool>& guessed);
    void drop_repeated();

    struct TitleKeys {
        std::vector<std::string> whole;   // `title_key` każdej nazwy
        std::vector<std::string> starts;  // `title_start` każdej nazwy
        // To samo dla dalszych części tytułu („Marka - Tytuł - Opis”).
        std::vector<std::pair<std::string, std::string>> parts;
    };
    const TitleKeys& keys_of(const std::string& title);

    std::vector<Node> nodes_{Node{}};
    std::unordered_map<std::string, TitleKeys> keys_;  // drzewo powstaje od nowa przy każdej paczce serii
    std::vector<std::int64_t> released_;
    // Na pozycję biblioteki: numer tytułu i numer pary premiera + liczby z tytułu; -1 = nieznane.
    std::vector<std::pair<int, int>> same_;
    bool nested_ = false;
};

}  // namespace es::ui
