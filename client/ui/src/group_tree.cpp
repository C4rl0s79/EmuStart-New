#include "es/ui/group_tree.hpp"

#include "es/cli/app/art_provider.hpp"

#include <QString>

#include <algorithm>
#include <array>
#include <iterator>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace es::ui {

namespace {

using Names = std::vector<std::string>;
using Links = std::map<std::string, Names>;
constexpr std::string_view kSeries = "series:";
constexpr std::array<std::string_view, 4> kEditions{" Edition", " Demo", " Remastered", " Cut"};
constexpr std::size_t kGuests = 4;      // tyle marek przy jednej grze to składanka albo goście
constexpr std::size_t kMaxDepth = 40;   // dane z sieci: łańcuch serii nadrzędnych
constexpr std::size_t kMaxAbove = 256;  // nadrzędne jednej serii

std::unordered_map<std::string_view, int> index_of(const std::vector<api::LibraryItem>& items) {
    std::unordered_map<std::string_view, int> out;
    out.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        out.emplace(items[i].id, static_cast<int>(i));
    }
    return out;
}

void unique(std::vector<int>& v) {
    std::ranges::sort(v);
    const auto rest = std::ranges::unique(v);
    v.erase(rest.begin(), rest.end());
}

// „tytuł 2 część 3” → „2.3.”
std::string numbers(std::string_view title) {
    std::string out;
    for (std::size_t i = 0; i < title.size(); ++i) {
        if (title[i] >= '0' && title[i] <= '9') {
            out += title[i];
            if (i + 1 == title.size() || title[i + 1] < '0' || title[i + 1] > '9') {
                out += '.';
            }
        }
    }
    return out;
}

// Serie nadrzędne wszystkich poziomów (bez samej serii, chyba że dane są zapętlone).
class Ancestors {
public:
    explicit Ancestors(const Links& up) : up_(&up) {}

    const std::set<std::string>& of(const std::string& name) {
        const auto [it, fresh] = known_.try_emplace(name);
        if (fresh) {
            Names queue{name};
            while (!queue.empty() && it->second.size() < kMaxAbove) {
                const auto next = up_->find(queue.back());
                queue.pop_back();
                if (next == up_->end()) {
                    continue;
                }
                for (const std::string& p : next->second) {
                    if (it->second.insert(p).second) {
                        queue.push_back(p);
                    }
                }
            }
        }
        return it->second;
    }

private:
    const Links* up_;
    std::map<std::string, std::set<std::string>> known_;
};

// Serie znane z innych gier: po tytule, po początku tytułu i po nazwie serii.
class KnownSeries {
public:
    void add(const std::vector<std::string>& whole, const std::vector<std::string>& starts,
             const Names& series) {
        for (const std::string& key : whole) {
            common(titles_, key, series);
        }
        for (const std::string& key : starts) {
            Shared& s = common(starts_, key, series);
            if (s.title.empty()) {
                s.title = whole.front();
            } else {
                s.many = s.many || s.title != whole.front();
            }
        }
        for (const std::string& name : series) {
            if (seen_.insert(name).second) {
                names_[cli::app::title_key(name)].push_back(name);
            }
        }
    }

    // Trafność na grach o znanej serii: ten sam tytuł 99%, początek jak u dwóch różnych gier 98%, początek
    // równy nazwie serii 93%.
    [[nodiscard]] Names guess(const std::vector<std::string>& whole, const std::vector<std::string>& bases,
                              const std::vector<std::string>& starts) const {
        for (const auto* keys : {&whole, &bases}) {
            for (const std::string& key : *keys) {
                if (const auto it = titles_.find(key); it != titles_.end() && !it->second.series.empty()) {
                    return it->second.series;
                }
            }
        }
        for (const std::string& key : starts) {
            if (const auto it = starts_.find(key);
                it != starts_.end() && it->second.many && !it->second.series.empty()) {
                return it->second.series;
            }
        }
        for (const std::string& key : starts) {
            if (const auto it = names_.find(key); it != names_.end() && it->second.size() == 1) {
                return it->second;
            }
        }
        return {};
    }

private:
    struct Shared {
        Names series;  // wspólne dla wszystkich gier o tym kluczu
        std::string title;
        bool many = false;  // co najmniej dwa różne tytuły
    };
    static Shared& common(std::unordered_map<std::string, Shared>& all, const std::string& key,
                          const Names& series) {
        const auto [it, fresh] = all.try_emplace(key);
        if (fresh) {
            it->second.series = series;
        } else {
            std::erase_if(it->second.series,
                          [&](const std::string& n) { return std::ranges::find(series, n) == series.end(); });
        }
        return it->second;
    }

    std::unordered_map<std::string, Shared> titles_;
    std::unordered_map<std::string, Shared> starts_;
    std::unordered_map<std::string, Names> names_;
    std::set<std::string> seen_;
};

// Serwisy piszą tę samą serię różnie („The X”, „x”, „X video games”): zostaje jedna pisownia, najczęstsza w
// bibliotece.
std::vector<api::GameSeries> one_spelling(std::vector<api::GameSeries> all) {
    std::unordered_map<std::string, std::string> keys;
    const auto key_of = [&](const std::string& name) -> const std::string& {
        const auto [it, fresh] = keys.try_emplace(name);
        if (fresh) {
            std::string key = cli::app::title_key(name);
            for (const std::string_view tail : {"videogameseries", "videogames", "videogame"}) {
                if (key.size() > tail.size() && key.ends_with(tail)) {
                    key.resize(key.size() - tail.size());
                    break;
                }
            }
            it->second = key.empty() ? name : std::move(key);
        }
        return it->second;
    };
    std::map<std::string, std::map<std::string, int>> used;
    for (const api::GameSeries& s : all) {
        for (const std::string& name : s.series.value_or(Names{})) {
            ++used[key_of(name)][name];
        }
        for (const std::string& name : s.groups) {
            ++used[key_of(name)][name];
        }
        if (s.target.starts_with(kSeries)) {
            const std::string name = s.target.substr(kSeries.size());
            used[key_of(name)].try_emplace(name);
        }
    }
    // Gry z biblioteki przy każdej nazwie, bez względu na pisownię.
    std::unordered_map<std::string, int> own;
    for (const api::GameSeries& s : all) {
        if (!s.target.starts_with(kSeries)) {
            std::set<std::string> names;
            for (const std::string& name : s.series.value_or(Names{})) {
                names.insert(key_of(name));
            }
            for (const std::string& name : s.groups) {
                names.insert(key_of(name));
            }
            for (const std::string& name : names) {
                ++own[name];
            }
        }
    }
    std::unordered_map<std::string, std::string> best;
    for (const auto& [key, names] : used) {
        // „X (Koei)” tylko wtedy, gdy nikt nie pisze samego „X”.
        best[key] = std::ranges::max_element(names, {}, [](const auto& n) {
                        return std::pair(!n.first.contains(" ("), n.second);
                    })->first;
    }
    const auto rename = [&](Names& names) {
        Names out;
        for (const std::string& name : names) {
            if (const std::string& one = best[key_of(name)]; std::ranges::find(out, one) == out.end()) {
                out.push_back(one);
            }
        }
        names = std::move(out);
    };
    for (api::GameSeries& s : all) {
        if (s.series && s.target.starts_with(kSeries)) {
            // Związek zapisany przy innej pisowni dotyczy małej grupy o tej samej nazwie („marvel” z trzema
            // grami): dużej marki nie wkłada pod mniejszą od niej serię.
            const std::string child = s.target.substr(kSeries.size());
            const std::string& key = key_of(child);
            std::erase_if(*s.series, [&](const std::string& p) {
                const std::string& parent = key_of(p);
                return (best[key] != child || best[parent] != p) && own[parent] > 0 && own[parent] < own[key];
            });
        }
        if (s.series) {
            rename(*s.series);
        }
        rename(s.groups);
        if (s.target.starts_with(kSeries)) {
            const std::string name = best[key_of(s.target.substr(kSeries.size()))];
            s.target = std::string(kSeries) + name;
            if (s.series) {
                std::erase(*s.series, name);
            }
        }
    }
    // Jedna pisownia potrafi zamknąć pętlę („X” → „X RPG” → „X video games”): zostaje większa nad mniejszą.
    Links up;
    for (const api::GameSeries& s : all) {
        if (s.series && s.target.starts_with(kSeries)) {
            up[s.target.substr(kSeries.size())].append_range(*s.series);
        }
    }
    Ancestors above(up);
    for (api::GameSeries& s : all) {
        if (s.series && s.target.starts_with(kSeries)) {
            const std::string name = s.target.substr(kSeries.size());
            std::erase_if(*s.series, [&](const std::string& p) {
                return above.of(p).contains(name) && own[key_of(p)] < own[key_of(name)];
            });
        }
    }
    return all;
}

// Gra i nazwy, do których należy.
struct Placed {
    int item = 0;
    int title = -1;  // numer tytułu; -1 = nieznany
    Names series;
    Names groups;
    bool fixed = false;    // ręcznie albo demo: bez nowych grup
    bool guessed = false;  // seria od innych gier, nie od dostawcy

    [[nodiscard]] Names all() const {
        Names out = series;
        std::ranges::copy_if(groups, std::back_inserter(out), [&](const std::string& n) {
            return std::ranges::find(series, n) == series.end();
        });
        return out;
    }
};

// „Marka: Gra 2” → „ marka gra 2 ”, do szukania całej nazwy w innej.
std::string words(std::string_view name) {
    std::string out = " ";
    while (!name.empty()) {
        const std::size_t end = std::min(name.find(' '), name.size());
        std::string_view word = name.substr(0, end);
        for (const std::string_view tail : {"'s", "’s"}) {  // „Marka's Gra” to też „Marka”
            if (word.size() > tail.size() && word.ends_with(tail)) {
                word.remove_suffix(tail.size());
            }
        }
        if (const std::string key = cli::app::title_key(word); !key.empty() && key != "the") {
            out += key;
            out += ' ';
        }
        name.remove_prefix(std::min(end + 1, name.size()));
    }
    return out;
}

// Do której serii z góry listy należy nazwa (8-90).
class Brands {
public:
    Brands(const std::vector<Placed>& games, Ancestors& above) : above_(&above) {
        for (const Placed& g : games) {
            const Names all = g.all();
            for (const std::string& name : all) {
                beside_[name].insert(all.begin(), all.end());
            }
        }
    }

    const std::string& words_of(const std::string& name) {
        const auto [it, fresh] = words_.try_emplace(name);
        if (fresh) {
            it->second = words(name);
        }
        return it->second;
    }

    // Jedna nazwa: gry leżą wprost w niej. Kilka: to seria łącząca marki, podseria w każdej z nich.
    const std::set<std::string>& tops(const std::string& name, std::size_t depth = 0) {
        const auto [it, fresh] = tops_.try_emplace(name, std::set{name});  // także kres pętli w danych
        if (fresh && depth < kMaxDepth) {
            std::set<std::string> related = above_->of(name);
            related.insert_range(beside_[name]);
            std::set<std::string> found;
            for (const std::string& other : related) {
                if (carries(name, other)) {
                    found.insert_range(tops(other, depth + 1));
                }
            }
            found.erase(name);
            if (!found.empty()) {
                it->second = std::move(found);
            }
        }
        return it->second;
    }

private:
    // Nazwa zawiera nazwę spokrewnionej serii albo zaczyna się tym samym słowem co jej nadrzędna.
    bool carries(const std::string& name, const std::string& other) {
        const std::string& a = words_of(name);
        const std::string& b = words_of(other);
        if (b.size() < 3) {
            return false;
        }
        if (a == b) {
            return other < name;  // „X” i „The X” to jedna seria
        }
        return a.contains(b) || (above_->of(name).contains(other) && !above_->of(other).contains(name) &&
                                 a.starts_with(b.substr(0, b.find(' ', 1) + 1)));
    }

    Ancestors* above_;
    std::map<std::string, std::set<std::string>> beside_;  // nazwy podane przy tych samych grach
    std::map<std::string, std::string> words_;
    std::map<std::string, std::set<std::string>> tops_;
};

}  // namespace

const GroupTree::TitleKeys& GroupTree::keys_of(const std::string& title) {
    const auto [it, fresh] = keys_.try_emplace(title);
    if (fresh) {
        it->second.words = words(title);
        const auto add = [](std::vector<std::string>& to, std::string key) {
            if (!key.empty() && std::ranges::find(to, key) == to.end()) {
                to.push_back(std::move(key));
            }
        };
        for (const std::string& name : cli::app::title_names(title)) {
            add(it->second.whole, cli::app::title_key(name));
            add(it->second.starts, cli::app::title_start(name));
            // Do samej pierwszej części („Pinball - …”) tylko od wydania: inaczej to zwykle inna gra.
            const bool edition =
                std::ranges::any_of(kEditions, [&](std::string_view word) { return name.ends_with(word); });
            std::string_view rest = name;
            if (rest.ends_with(" Demo")) {  // demo to ta sama gra, więc nie tworzy z nią serii
                rest.remove_suffix(5);
                add(it->second.whole, cli::app::title_key(rest));
            }
            for (;;) {
                const auto before = [&](std::string_view text) {
                    const auto dash = text.rfind(" - ");
                    const auto colon = text.rfind(": ");
                    return dash == std::string_view::npos    ? colon
                           : colon == std::string_view::npos ? dash
                                                             : std::max(dash, colon);
                };
                const auto cut = before(rest);
                if (cut == std::string_view::npos || cut == 0 ||
                    (!edition && before(rest.substr(0, cut)) == std::string_view::npos)) {
                    break;
                }
                rest = rest.substr(0, cut);
                add(it->second.bases, cli::app::title_key(rest));
            }
        }
    }
    return it->second;
}

void GroupTree::build_series(const std::vector<api::LibraryItem>& items,
                             const std::vector<api::GameSeries>& given) {
    const auto series = one_spelling(given);
    nodes_.assign(1, Node{});
    released_.assign(items.size(), 0);
    same_.assign(items.size(), {-1, -1});
    std::map<std::string, int> titles;
    std::map<std::pair<std::int64_t, std::string>, int> premieres;
    nested_ = true;
    const auto index = index_of(items);

    Links up;
    std::vector<Placed> games;
    if (keys_.size() > 2 * items.size()) {
        keys_.clear();  // tytuły sprzed zmian biblioteki
    }
    const auto title_of = [&](std::size_t at) {
        // Nazwy „A / B” to jedna gra, więc także ten sam numer co „A” i „B”.
        const auto& whole = keys_of(items[at].title).whole;
        int id = -1;
        for (const std::string& key : whole) {
            if (const auto it = titles.find(key); it != titles.end()) {
                id = it->second;
                break;
            }
        }
        for (const std::string& key : whole) {
            id = id < 0 ? static_cast<int>(titles.size()) : id;
            titles.try_emplace(key, id);
        }
        return id;
    };
    KnownSeries known;
    std::vector<bool> listed(items.size());
    // Tytuł dema bywa taki sam jak tytuł gry na Amigę.
    const auto demo = [&](std::size_t at) { return items[at].system_id == "amigawhddemos"; };
    for (const api::GameSeries& s : series) {
        if (!s.series) {
            continue;
        }
        if (s.target.starts_with(kSeries)) {
            up[s.target.substr(kSeries.size())].append_range(*s.series);
        } else if (const auto it = index.find(s.target); it != index.end()) {
            const auto at = static_cast<std::size_t>(it->second);
            released_[at] = s.order;
            const auto& keys = keys_of(items[at].title);
            if (!keys.whole.empty()) {
                same_[at].first = title_of(at);
                if (s.order != 0) {
                    same_[at].second = premieres
                                           .try_emplace({s.order, numbers(keys.whole.front())},
                                                        static_cast<int>(premieres.size()))
                                           .first->second;
                }
            }
            if (s.series->empty() && !s.manual && !demo(at)) {
                continue;  // seria od innych gier, niżej
            }
            listed[at] = true;
            games.push_back({it->second, same_[at].first, *s.series, s.groups, s.manual || demo(at)});
            if (!s.series->empty() && !s.manual && !keys.whole.empty()) {
                known.add(keys.whole, keys.starts, *s.series);
            }
        }
    }
    std::unordered_map<int, const Names*> brands;
    for (const api::GameSeries& s : series) {
        if (const auto it = index.find(s.target); it != index.end()) {
            brands[it->second] = &s.groups;
        }
    }
    for (std::size_t at = 0; at < items.size(); ++at) {
        if (listed[at] || demo(at)) {
            continue;
        }
        const auto& keys = keys_of(items[at].title);
        Names found = known.guess(keys.whole, keys.bases, keys.starts);
        const auto brand = brands.find(static_cast<int>(at));
        if (found.empty() && brand == brands.end()) {
            continue;
        }
        if (same_[at].first < 0 && !keys.whole.empty()) {
            same_[at].first = title_of(at);
        }
        games.push_back({static_cast<int>(at), same_[at].first, std::move(found),
                         brand == brands.end() ? Names{} : *brand->second, false, true});
    }

    Ancestors above(up);
    Brands brands_of(games, above);
    std::vector<std::set<Path>> places;
    std::map<std::string, std::vector<int>> inside;  // gry każdej serii z góry listy
    const auto put = [&](std::set<Path>& to, const std::string& name) {
        const auto& tops = brands_of.tops(name);
        for (const std::string& top : tops) {
            to.insert(tops.size() == 1 ? Path{top} : Path{top, name});
        }
    };
    for (const Placed& g : games) {
        Names names = g.series.empty() ? g.groups : g.series;
        if (!g.fixed) {
            const std::string& title = keys_of(items[static_cast<std::size_t>(g.item)].title).words;
            std::set<std::string> more(g.groups.begin(), g.groups.end());
            for (const std::string& name : names) {
                more.insert_range(above.of(name));
            }
            const auto named = [&](const std::string& name) {
                return brands_of.words_of(name).size() > 2 && title.contains(brands_of.words_of(name));
            };
            if (g.series.empty() && (names.size() >= kGuests || std::ranges::any_of(names, named))) {
                names.clear();
            }
            std::ranges::copy_if(more, std::back_inserter(names), named);
        }
        auto& to = places.emplace_back();
        for (const std::string& name : names) {
            put(to, name);
        }
        for (const Path& p : to) {
            inside[p.front()].push_back(g.item);
        }
    }
    std::map<std::string, bool> lone;
    for (auto& [name, all] : inside) {
        lone[name] = one_game(std::move(all));
    }
    for (std::size_t i = 0; i < games.size(); ++i) {
        const Placed& g = games[i];
        auto& to = places[i];
        // Seria jednej gry nie ma kafla, więc gra stoi też w nadrzędnej.
        if (std::ranges::all_of(to, [&](const Path& p) { return lone[p.front()]; })) {
            for (const std::string& name : g.series) {
                if (const auto it = up.find(name); it != up.end()) {
                    for (const std::string& parent : it->second) {
                        put(to, parent);
                    }
                }
            }
            if (g.groups.size() < kGuests) {
                for (const std::string& name : g.groups) {
                    put(to, name);
                }
            }
        }
        for (const Path& p : to) {
            // Gra z podserii nie stoi drugi raz obok niej.
            const bool below = p.size() == 1 && std::ranges::any_of(to, [&](const Path& other) {
                                   return other.size() == 2 && other.front() == p.front();
                               });
            if (!below) {
                insert(p, g.item);
            }
        }
    }
    // Marka z samą podserią, która stoi też w innej marce, powtarzałaby jej kafel (8-51).
    const auto hollow = [&](int node) { return at(node).games.empty() && at(node).children.size() == 1; };
    const auto tops = nodes_.front().children;
    for (const auto& [name, node] : tops) {
        if (hollow(node) && std::ranges::any_of(tops, [&](const auto& other) {
                return !hollow(other.second) &&
                       at(other.second).children.contains(at(node).children.begin()->first);
            })) {
            nodes_.front().children.erase(name);
        }
    }
}

void GroupTree::build_collections(const std::vector<api::LibraryItem>& items,
                                  const std::vector<api::CollectionEntry>& collections) {
    nodes_.assign(1, Node{});
    released_.clear();
    nested_ = false;
    const auto index = index_of(items);
    std::map<QString, std::string> spelling;  // „rpg” i „RPG” z dwóch urządzeń to jedna kolekcja
    for (const api::CollectionEntry& c : collections) {
        if (const auto it = index.find(c.game); c.member && it != index.end()) {
            const auto name =
                spelling.try_emplace(QString::fromStdString(c.name).toCaseFolded(), c.name).first;
            insert({name->second}, it->second);
        }
    }
}

int GroupTree::find(const Path& path) const {
    int node = 0;
    for (const std::string& name : path) {
        const auto it = at(node).children.find(name);
        if (it == at(node).children.end()) {
            return -1;
        }
        node = it->second;
    }
    return node;
}

void GroupTree::insert(const Path& path, int item) {
    std::size_t node = 0;
    for (const std::string& name : path) {
        const auto [it, fresh] = nodes_[node].children.try_emplace(name, static_cast<int>(nodes_.size()));
        node = static_cast<std::size_t>(it->second);
        if (fresh) {
            nodes_.push_back(Node{name, {}, {}});
        }
    }
    nodes_[node].games.push_back(item);
}

void GroupTree::collect(int node, bool all, const Rules& rules, std::vector<int>& out) const {
    all = all || rules.named(at(node).name);
    for (const int i : at(node).games) {
        if (rules.shown(i) && (all || rules.found(i))) {
            out.push_back(i);
        }
    }
    for (const auto& [name, child] : at(node).children) {
        collect(child, all, rules, out);
    }
}

// Wszystkie pozycje to jedna gra: łączy je ten sam tytuł albo premiera, także przez inną pozycję.
bool GroupTree::one_game(std::vector<int> items) const {
    std::set<int> titles;
    std::set<int> premieres;
    const auto take = [&](int item) {
        const auto [title, premiere] = same_[static_cast<std::size_t>(item)];
        titles.insert(title);
        premieres.insert(premiere);
    };
    if (!items.empty()) {
        take(items.back());
        items.pop_back();
    }
    while (std::erase_if(items, [&](int item) {
               const auto [title, premiere] = same_[static_cast<std::size_t>(item)];
               const bool same =
                   (title >= 0 && titles.contains(title)) || (premiere >= 0 && premieres.contains(premiere));
               if (same) {
                   take(item);
               }
               return same;
           }) > 0) {
    }
    return items.empty();
}

GroupTree::Level GroupTree::level_at(int node, const Path& path, bool all, const Rules& rules) const {
    Level out;
    for (const int i : at(node).games) {
        if (rules.shown(i) && (all || rules.found(i))) {
            out.games.push_back(i);
        }
    }
    for (const auto& [name, child] : at(node).children) {
        Tile tile{path, {}};
        tile.path.push_back(name);
        collect(child, all, rules, tile.games);
        unique(tile.games);
        if (tile.games.empty()) {
            continue;
        }
        if (nested_) {
            std::vector<int> whole;  // bez szukania: seria nie znika, gdy pasuje jedna jej gra
            collect(child, true, rules, whole);
            unique(whole);
            if (one_game(std::move(whole))) {
                if (!path.empty()) {
                    out.games.insert(out.games.end(), tile.games.begin(), tile.games.end());
                }
                continue;
            }
            Level inside = level_at(child, tile.path, all || rules.named(name), rules);
            if (inside.games.empty() && inside.tiles.size() == 1) {
                tile = std::move(inside.tiles.front());  // sam już zszedł najniżej, jak się da
            }
        }
        out.tiles.push_back(std::move(tile));
    }
    unique(out.games);
    return out;
}

GroupTree::Level GroupTree::level(const Path& path, const Rules& rules) const {
    const int node = find(path);
    return node < 0 ? Level{} : level_at(node, path, std::ranges::any_of(path, rules.named), rules);
}

std::vector<int> GroupTree::games(const Path& path) const {
    std::vector<int> out;
    if (const int node = find(path); node >= 0) {
        collect(node, true,
                {.shown = [](int) { return true; },
                 .found = {},
                 .named = [](const std::string&) { return false; }},
                out);
    }
    unique(out);
    return out;
}

}  // namespace es::ui
