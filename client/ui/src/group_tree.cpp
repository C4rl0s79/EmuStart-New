#include "es/ui/group_tree.hpp"

#include "es/cli/app/art_provider.hpp"

#include <QString>

#include <algorithm>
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

// Które grupy zawierają się w których: po różnych tytułach w całej bibliotece, z grami podgrup.
class Sizes {
public:
    Sizes(const std::vector<Placed>& games, Ancestors& above) : above_(&above) {
        for (const Placed& g : games) {
            for (const std::string& name : g.all()) {
                members_[name].push_back(g.title);
                for (const std::string& a : above.of(name)) {
                    members_[a].push_back(g.title);
                }
            }
            for (const std::string& name : g.series) {
                ++kind_[name];
            }
            for (const std::string& name : g.groups) {
                --kind_[name];
            }
        }
        for (auto& [name, titles] : members_) {
            unique(titles);
        }
    }

    [[nodiscard]] std::size_t of(const std::string& name) const {
        const auto it = members_.find(name);
        return it == members_.end() ? 0 : it->second.size();
    }
    [[nodiscard]] bool narrower(const std::string& a, const std::string& b) const { return of(a) < of(b); }
    // Wszystkie gry `a` należą też do większej `b`.
    bool inside(const std::string& a, const std::string& b) {
        const auto [it, fresh] = inside_.try_emplace({a, b});
        if (fresh) {
            it->second = above_->of(a).contains(b) ||
                         (narrower(a, b) && std::ranges::includes(members_.at(b), members_.at(a)));
        }
        return it->second;
    }

    // Mają wspólną nadrzędną i żadna nie leży nad drugą.
    bool siblings(const std::string& a, const std::string& b) {
        const auto& up = above_->of(b);
        return !up.contains(a) && !above_->of(a).contains(b) &&
               std::ranges::any_of(above_->of(a), [&](const std::string& n) { return up.contains(n); });
    }
    // `a` może być podgrupą `b`: mniejsza, która leży w niej co najmniej w połowie albo ma z nią wspólną
    // nadrzędną (inaczej kilka gier łączących dwie obce serie robiłoby z jednej część drugiej), albo większy
    // świat z tej samej rodziny, gdy obejmuje mniej niż połowę serii.
    bool part_of(const std::string& a, const std::string& b) {
        const auto [it, fresh] = part_.try_emplace({a, b});
        if (fresh && !above_->of(b).contains(a)) {
            std::vector<int> common;
            std::ranges::set_intersection(members_.at(a), members_.at(b), std::back_inserter(common));
            it->second = narrower(a, b)
                             ? common.size() * 2 >= of(a) || above_->of(a).contains(b) || siblings(a, b)
                             : world(a) && !world(b) && common.size() * 2 < of(b) && siblings(a, b);
        }
        return it->second;
    }

private:
    // Częściej podawana jako świat albo marka niż jako seria.
    [[nodiscard]] bool world(const std::string& name) const {
        const auto it = kind_.find(name);
        return it != kind_.end() && it->second < 0;
    }

    Ancestors* above_;
    std::map<std::string, std::vector<int>> members_;
    std::map<std::string, int> kind_;
    std::map<std::pair<std::string, std::string>, bool> part_;
    std::map<std::pair<std::string, std::string>, bool> inside_;
};

// Węższe grupy gry wewnątrz `path`: najpierw najszersze, w nich następne.
void nest(const Names& names, Sizes& sizes, const GroupTree::Path& path, std::set<GroupTree::Path>& out) {
    const std::string& last = path.back();
    Names inner;
    for (const std::string& n : names) {
        if (sizes.part_of(n, last) && std::ranges::find(path, n) == path.end()) {
            inner.push_back(n);
        }
    }
    bool deeper = false;
    for (const std::string& n : inner) {
        const bool covered = std::ranges::any_of(
            inner, [&](const std::string& other) { return other != n && sizes.inside(n, other); });
        if (!covered && out.size() < kMaxPaths && path.size() < kMaxDepth) {
            deeper = true;
            auto next = path;
            next.push_back(n);
            nest(inner, sizes, next, out);
        }
    }
    if (!deeper) {
        out.insert(path);
    }
}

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
            for (std::string_view rest = name;;) {
                const auto dash = rest.find(" - ");
                const auto colon = rest.find(": ");
                if (std::min(dash, colon) == std::string_view::npos) {
                    break;
                }
                rest.remove_prefix(dash < colon ? dash + 3 : colon + 2);
                const auto part = rest.substr(0, std::min(rest.find(" - "), rest.find(": ")));
                auto key = cli::app::title_key(part);
                if (key.size() >= 4) {  // „II”, „Vol” pasowałyby do wszystkiego
                    it->second.parts.emplace_back(std::move(key), cli::app::title_start(part));
                }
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
        Names found = known.guess(keys.whole, keys.starts);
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

    // Brakujące „należy do”: wszystkie gry węższej serii są w szerszej, a nazwa szerszej w nazwie węższej.
    {
        std::vector<Placed> sure;  // tylko dane dostawcy
        for (const Placed& g : games) {
            if (!g.fixed) {
                sure.push_back(g);
                if (g.guessed) {
                    sure.back().series.clear();
                }
            }
        }
        Ancestors above(up);
        Sizes sizes(sure, above);
        std::set<std::pair<std::string, std::string>> links;
        for (const Placed& g : sure) {
            const Names all = g.all();
            for (const std::string& a : all) {
                for (const std::string& b : all) {
                    if (a != b && sizes.of(a) >= 2 && sizes.of(b) * 2 >= sizes.of(a) * 3 &&
                        !above.of(a).contains(b) && sizes.inside(a, b)) {
                        links.emplace(a, b);
                    }
                }
            }
        }
        for (const auto& [a, b] : links) {
            const std::string name = cli::app::title_key(b);
            if (!name.empty() && cli::app::title_key(a).contains(name)) {
                up[a].push_back(b);
            }
        }
    }

    // Serie i światy od gier o tym samym tytule albo części tytułu, tylko spokrewnione z tym, co gra już ma.
    {
        KnownSeries named;
        for (const Placed& g : games) {
            const auto& keys = keys_of(items[static_cast<std::size_t>(g.item)].title);
            if (const Names all = g.all(); !g.fixed && !g.guessed && !all.empty() && !keys.whole.empty()) {
                named.add(keys.whole, keys.starts, all);
            }
        }
        Ancestors above(up);
        for (Placed& g : games) {
            if (g.fixed) {
                continue;
            }
            const auto& keys = keys_of(items[static_cast<std::size_t>(g.item)].title);
            std::set<std::string> own;
            for (const std::string& name : g.all()) {
                own.insert(name);
                own.insert_range(above.of(name));
            }
            const auto take = [&](const Names& found) {
                const bool related = std::ranges::any_of(found, [&](const std::string& n) {
                    return own.contains(n) || std::ranges::any_of(above.of(n), [&](const std::string& a) {
                               return own.contains(a);
                           });
                });
                if (related) {
                    std::ranges::copy_if(found, std::back_inserter(g.groups),
                                         [&](const std::string& n) { return !own.contains(n); });
                    own.insert_range(found);
                }
            };
            take(named.guess(keys.whole, keys.starts));
            for (const auto& [whole, start] : keys.parts) {
                take(named.guess({whole}, {start}));
            }
        }
    }

    // Seria bez nadrzędnej trafia do nie mniejszego świata albo marki, którą ma co najmniej połowa jej gier.
    {
        Ancestors above(up);
        const Sizes sizes(games, above);
        std::map<std::string, std::pair<int, std::map<std::string, int>>> votes;
        std::map<std::string, int> sure;  // głosy gier o serii od dostawcy
        for (const Placed& g : games) {
            std::set<std::string> tops;
            for (const std::string& name : g.series) {
                if (!up.contains(name) || up.at(name).empty()) {
                    tops.insert(name);
                }
                for (const std::string& a : above.of(name)) {
                    if (!up.contains(a) || up.at(a).empty()) {
                        tops.insert(a);
                    }
                }
            }
            const Names worlds = above.lowest(g.groups);
            for (const std::string& top : tops) {
                auto& [all, by_world] = votes[top];
                ++all;
                sure[top] += g.guessed ? 0 : 1;
                for (const std::string& w : worlds) {
                    if (w != top && !above.of(w).contains(top)) {
                        ++by_world[w];
                    }
                }
            }
        }
        for (const auto& [top, vote] : votes) {
            // Seria jednej gry nie ma kafla: bez marki znikłaby z list, więc wydania o serii zgadniętej z
            // tytułu nie są tu głosem przeciw.
            const int all = sizes.of(top) == 1 ? sure[top] : vote.first;
            for (const auto& [world, n] : vote.second) {
                if (n * 2 >= all && !sizes.narrower(world, top)) {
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
    const auto paths_of = [&](const std::string& name) -> const std::vector<Path>& {
        const auto [it, fresh] = paths.try_emplace(name);
        if (fresh) {
            Names stack;
            climb(direct, name, stack, it->second);
        }
        return it->second;
    };
    Sizes sizes(games, above);
    for (const Placed& g : games) {
        const Names names = g.all();
        Names base = g.series.empty() ? g.groups : g.series;
        // Świat zapisany jako część serii tej gry: gra idzie do niego.
        for (const std::string& w : g.groups) {
            if (std::ranges::any_of(g.series,
                                    [&](const std::string& n) { return above.of(w).contains(n); })) {
                base.push_back(w);
            }
        }
        std::set<Path> out;
        for (const std::string& name : above.lowest(base)) {
            for (const Path& p : paths_of(name)) {
                nest(names, sizes, p, out);
            }
            // Podgrupa z tej samej rodziny ma też własne miejsce pod wspólną nadrzędną, ze wszystkimi grami.
            for (const std::string& w : names) {
                if (sizes.part_of(w, name) && sizes.siblings(w, name) && out.size() < kMaxPaths) {
                    out.insert_range(paths_of(w));
                }
            }
        }
        for (const Path& p : out) {
            insert(p, g.item);
        }
    }
    std::vector<bool> guessed(items.size());
    for (const Placed& g : games) {
        guessed[static_cast<std::size_t>(g.item)] = g.guessed;
    }
    for (const auto& [name, node] : nodes_.front().children) {
        drop_unproven(node, guessed);
    }
    drop_repeated();
}

// Kafel z samej góry, który ze wszystkimi swoimi grami stoi też wewnątrz innego, zostaje tylko tam (8-51).
void GroupTree::drop_repeated() {
    struct Top {
        std::string name;
        std::string shown;
        std::vector<int> games;
        std::set<std::string> inside;  // nazwy kafli widocznych na dalszych poziomach
    };
    const Rules all{
        .shown = [](int) { return true; }, .found = {}, .named = [](const std::string&) { return false; }};
    const auto games_of = [&](int node) {
        std::vector<int> out;
        collect(node, true, all, out);
        unique(out);
        return out;
    };
    // Kafel z jedyną podgrupą od razu ją otwiera i nosi jej nazwę.
    const auto shown = [&](int node) {
        while (at(node).games.empty() && at(node).children.size() == 1) {
            node = at(node).children.begin()->second;
        }
        return at(node).name;
    };
    std::vector<Top> tops;
    for (const auto& [name, node] : nodes_.front().children) {
        Top top{name, shown(node), games_of(node), {}};
        if (one_game(top.games)) {
            continue;  // to nie kafel
        }
        std::vector<int> queue{node};
        while (!queue.empty()) {
            const int n = queue.back();
            queue.pop_back();
            for (const auto& [child, id] : at(n).children) {
                if (!one_game(games_of(id))) {
                    top.inside.insert(shown(id));
                    queue.push_back(id);
                }
            }
        }
        tops.push_back(std::move(top));
    }
    // Od najmniejszego i tylko względem tych, które zostają: z dwóch powtórzeń zawsze zostaje jedno.
    std::ranges::stable_sort(tops, {}, [](const Top& t) { return t.games.size(); });
    for (std::size_t i = 0; i < tops.size(); ++i) {
        const Top& t = tops[i];
        if (std::any_of(tops.begin() + static_cast<std::ptrdiff_t>(i) + 1, tops.end(), [&](const Top& o) {
                return o.inside.contains(t.shown) && std::ranges::includes(o.games, t.games);
            })) {
            nodes_.front().children.erase(t.name);
        }
    }
}

// Jedyna podgrupa, obok której są tylko gry o serii zgadniętej z tytułu: nic nie mówi, że do niej nie należą.
void GroupTree::drop_unproven(int node, const std::vector<bool>& guessed) {
    const Rules all{
        .shown = [](int) { return true; }, .found = {}, .named = [](const std::string&) { return false; }};
    for (const auto& [name, child] : at(node).children) {
        drop_unproven(child, guessed);
    }
    std::vector<int> beside = at(node).games;
    std::vector<int> groups;
    for (const auto& [name, child] : at(node).children) {
        std::vector<int> inside;
        collect(child, true, all, inside);
        unique(inside);
        if (one_game(inside)) {  // na liście to gra, nie kafelek
            beside.insert(beside.end(), inside.begin(), inside.end());
        } else {
            groups.push_back(child);
        }
    }
    if (groups.size() != 1 || beside.empty() ||
        !std::ranges::all_of(beside, [&](int i) { return guessed[static_cast<std::size_t>(i)]; })) {
        return;
    }
    const Node group = at(groups.front());
    Node& own = nodes_[static_cast<std::size_t>(node)];
    if (std::ranges::any_of(group.children, [&](const auto& c) { return own.children.contains(c.first); })) {
        return;
    }
    own.children.erase(group.name);
    own.games.insert(own.games.end(), group.games.begin(), group.games.end());
    own.children.insert(group.children.begin(), group.children.end());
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
