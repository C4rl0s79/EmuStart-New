#include "es/ui/group_tree.hpp"

#include "es/cli/app/art_provider.hpp"

#include <QString>

#include <algorithm>
#include <deque>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace es::ui {

namespace {

using Names = std::vector<std::string>;
using Links = std::map<std::string, Names>;
constexpr std::string_view kSeries = "series:";
constexpr std::size_t kMaxPaths = 64;  // dane z sieci: seria w wielu światach naraz
constexpr std::size_t kMaxDepth = 40;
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

    // Bez powtórzeń i bez nazw, które są poziomem wyżej nad inną z listy.
    Names lowest(const Names& names) {
        Names out;
        for (const std::string& n : names) {
            const bool above = std::ranges::any_of(names, [&](const std::string& other) {
                return other != n && of(other).contains(n) && !of(n).contains(other);
            });
            if (!above && std::ranges::find(out, n) == out.end()) {
                out.push_back(n);
            }
        }
        return out;
    }

private:
    const Links* up_;
    std::map<std::string, std::set<std::string>> known_;
};

void climb(const Links& up, const std::string& name, Names& stack, std::vector<GroupTree::Path>& out) {
    if (out.size() >= kMaxPaths) {
        return;
    }
    stack.push_back(name);
    bool top = true;
    if (const auto it = up.find(name); it != up.end() && stack.size() < kMaxDepth) {
        for (const std::string& p : it->second) {
            if (std::ranges::find(stack, p) == stack.end()) {
                top = false;
                climb(up, p, stack, out);
            }
        }
    }
    if (top) {
        out.emplace_back(stack.rbegin(), stack.rend());
    }
    stack.pop_back();
}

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
    [[nodiscard]] Names guess(const std::vector<std::string>& whole,
                              const std::vector<std::string>& starts) const {
        for (const std::string& key : whole) {
            if (const auto it = titles_.find(key); it != titles_.end() && !it->second.series.empty()) {
                return it->second.series;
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

}  // namespace

const GroupTree::TitleKeys& GroupTree::keys_of(const std::string& title) {
    const auto [it, fresh] = keys_.try_emplace(title);
    if (fresh) {
        const auto add = [](std::vector<std::string>& to, std::string key) {
            if (!key.empty() && std::ranges::find(to, key) == to.end()) {
                to.push_back(std::move(key));
            }
        };
        for (const std::string& name : cli::app::title_names(title)) {
            add(it->second.whole, cli::app::title_key(name));
            add(it->second.starts, cli::app::title_start(name));
        }
    }
    return it->second;
}

void GroupTree::build_series(const std::vector<api::LibraryItem>& items,
                             const std::vector<api::GameSeries>& series) {
    nodes_.assign(1, Node{});
    released_.assign(items.size(), 0);
    same_.assign(items.size(), {-1, -1});
    std::map<std::string, int> titles;
    std::map<std::pair<std::int64_t, std::string>, int> premieres;
    nested_ = true;
    const auto index = index_of(items);

    Links up;
    struct Placed {
        int item;
        const Names* series;
        const Names* groups;
    };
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
            up[s.target.substr(kSeries.size())] = *s.series;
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
            games.push_back({it->second, &*s.series, &s.groups});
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
    static const Names kNone;
    std::deque<Names> guessed;  // adresy w `games`
    for (std::size_t at = 0; at < items.size(); ++at) {
        if (listed[at] || demo(at)) {
            continue;
        }
        const auto& keys = keys_of(items[at].title);
        Names found = known.guess(keys.whole, keys.starts);
        const auto brand = brands.find(static_cast<int>(at));
        if (found.empty() && brand == brands.end()) {
            continue;
        }
        if (same_[at].first < 0 && !keys.whole.empty()) {
            same_[at].first = title_of(at);
        }
        guessed.push_back(std::move(found));
        games.push_back(
            {static_cast<int>(at), &guessed.back(), brand == brands.end() ? &kNone : brand->second});
    }

    // Seria bez nadrzędnej trafia do świata albo marki, którą ma co najmniej połowa jej gier.
    {
        Ancestors above(up);
        std::map<std::string, std::pair<int, std::map<std::string, int>>> votes;
        for (const Placed& g : games) {
            std::set<std::string> tops;
            for (const std::string& name : *g.series) {
                if (!up.contains(name) || up.at(name).empty()) {
                    tops.insert(name);
                }
                for (const std::string& a : above.of(name)) {
                    if (!up.contains(a) || up.at(a).empty()) {
                        tops.insert(a);
                    }
                }
            }
            const Names worlds = above.lowest(*g.groups);
            for (const std::string& top : tops) {
                auto& [all, by_world] = votes[top];
                ++all;
                for (const std::string& w : worlds) {
                    if (w != top && !above.of(w).contains(top)) {
                        ++by_world[w];
                    }
                }
            }
        }
        for (const auto& [top, vote] : votes) {
            for (const auto& [world, n] : vote.second) {
                if (n * 2 >= vote.first) {
                    up[top].push_back(world);
                }
            }
        }
    }

    Ancestors above(up);
    Links direct;
    for (const auto& [name, parents] : up) {
        direct[name] = above.lowest(parents);
    }
    std::map<std::string, std::vector<Path>> paths;
    for (const Placed& g : games) {
        for (const std::string& name : above.lowest(g.series->empty() ? *g.groups : *g.series)) {
            const auto [it, fresh] = paths.try_emplace(name);
            if (fresh) {
                Names stack;
                climb(direct, name, stack, it->second);
            }
            for (const Path& p : it->second) {
                insert(p, g.item);
            }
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
