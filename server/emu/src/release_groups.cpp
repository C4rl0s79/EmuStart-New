#include "es/srv/emu/release_groups.hpp"

#include "es/srv/emu/launchbox.hpp"
#include "es/srv/infra/audit_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace {

using api::ErrorCode;

struct Release {
    std::int64_t id = 0;
    std::int64_t flags = 0;
    std::int64_t had = 0;  // dotychczasowa gra główna, 0 = brak
    std::string system;
    int listed = 0;            // numer gry w `releases.json`, 0 = tytuł spoza listy
    std::int64_t entry = 0;    // pozycja w bazie LaunchBox, 0 = brak albo automat
    bool fixed = false;        // miejsce ustalił administrator
    std::int64_t target = 0;   // gra wskazana przez administratora, 0 = osobno
    std::string arcade;        // zestaw główny z MAME i FBNeo; puste na innych platformach
    std::vector<int> numbers;  // liczby z tytułu
    std::set<std::string> regions;
};

// Liczby z tytułu, także rzymskie II–IX.
std::vector<int> numbers_of(std::string_view title) {
    static constexpr std::array<std::string_view, 8> kRoman{"ii", "iii", "iv",   "v",
                                                            "vi", "vii", "viii", "ix"};
    std::vector<int> out;
    std::string word;
    const auto flush = [&] {
        if (!word.empty() && word.size() < 9 &&
            std::ranges::all_of(word, [](char c) { return c >= '0' && c <= '9'; })) {
            out.push_back(std::stoi(word));
        } else if (const auto it = std::ranges::find(kRoman, word); it != kRoman.end()) {
            out.push_back(static_cast<int>(it - kRoman.begin()) + 2);
        }
        word.clear();
    };
    for (const char c : title) {
        const char low = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        if ((low >= 'a' && low <= 'z') || (low >= '0' && low <= '9')) {
            word.push_back(low);
        } else {
            flush();
        }
    }
    flush();
    std::ranges::sort(out);
    return out;
}

// Gra ma najwyżej kilka wydań; setki pod jednym numerem to uszkodzone dane LaunchBox.
constexpr std::size_t kMaxReleases = 64;

// Ten sam kraj z różnymi numerami to dwie części; różne kraje numerują tę samą grę po swojemu.
bool other_part(const Release& a, const Release& b) {
    return a.numbers != b.numbers &&
           (std::ranges::includes(a.regions, b.regions) || std::ranges::includes(b.regions, a.regions));
}

// Automaty mają dwa emulatory i dwie kolekcje tych samych gier (8-76).
bool same_shelf(std::string_view a, std::string_view b) {
    const auto either = [](std::string_view system) { return system == "mame" || system == "fbneo"; };
    return a == b || (either(a) && either(b));
}

// Na liście stoi tytuł USA, potem europejski, potem japoński; beta i pirackie wydanie na końcu. Wydanie
// dołączone ręcznie nie zajmuje miejsca gry, do której je dołączono, a gra z MAME miejsca tej z FBNeo.
auto rank(const Release& r) {
    static constexpr std::array<std::string_view, 3> kOrder{"USA", "Europe", "Japan"};
    const auto at = std::ranges::find_if(
        kOrder, [&](std::string_view region) { return r.regions.contains(std::string(region)); });
    return std::tuple{r.target != 0, r.flags != 0, r.system == "mame", at - kOrder.begin(), r.id};
}

std::optional<std::vector<Release>> read(db::Database& db, const SystemsCatalog& systems) {
    // Automaty łączą się po zestawie głównym, nie po tytule.
    auto st = db.prepare(
        "SELECT g.id, g.title, g.flags, COALESCE(g.main_id, 0), g.system_id, "
        "CASE WHEN s.family = 'arcade' THEN 0 ELSE COALESCE(g.launchbox_id, 0) END, "
        "f.game_id IS NOT NULL, COALESCE(f.target_id, 0), COALESCE(v.regions_json, '[]'), "
        "COALESCE(v.base_title, '') FROM games g "
        "JOIN systems s ON s.id = g.system_id JOIN rom_variants v ON v.game_id = g.id "
        // Poprawka czeka, dopóki gra, do której dołączono wydanie, jest usunięta z dysku.
        "LEFT JOIN release_fix f ON f.game_id = g.id AND (f.target_id IS NULL OR EXISTS "
        "(SELECT 1 FROM games t WHERE t.id = f.target_id AND t.deleted = 0)) "
        "WHERE g.source = 'emu' AND g.deleted = 0 ORDER BY g.id");
    std::vector<Release> out;
    while (st) {
        const auto row = st->step();
        if (!row) {
            break;
        }
        if (!*row) {
            return out;
        }
        if (out.empty() || out.back().id != st->column_int(0)) {
            Release r;
            r.id = st->column_int(0);
            r.flags = st->column_int(2);
            r.had = st->column_int(3);
            r.system = st->column_text(4);
            r.entry = st->column_int(5);
            r.fixed = st->column_int(6) != 0;
            r.target = st->column_int(7);
            if (same_shelf(r.system, "mame")) {
                r.arcade = st->column_text(9);
            }
            const std::string title = st->column_text(1);
            r.numbers = numbers_of(title);
            if (const auto titles = systems.releases.find(r.system); titles != systems.releases.end()) {
                const auto at = titles->second.find(launchbox_key(title));
                r.listed = at == titles->second.end() ? 0 : at->second;
            }
            out.push_back(std::move(r));
        }
        boost::system::error_code ec;
        const auto regions = boost::json::parse(st->column_text(8), ec);
        if (!ec && regions.is_array()) {
            for (const auto& r : regions.get_array()) {
                if (r.is_string()) {
                    out.back().regions.emplace(r.get_string());
                }
            }
        }
    }
    return std::nullopt;
}

using Group = std::vector<std::size_t>;  // pozycje w liście wydań

// Każde wydanie zaczyna samo; `join` przenosi całą grupę do innej.
struct Groups {
    std::vector<std::size_t> of;
    std::vector<Group> members;

    explicit Groups(std::size_t count) : of(count), members(count) {
        for (std::size_t i = 0; i < count; ++i) {
            of[i] = i;
            members[i] = {i};
        }
    }
    void join(std::size_t to, std::size_t from) {
        to = of[to];
        from = of[from];
        if (to == from) {
            return;
        }
        for (const std::size_t i : members[from]) {
            of[i] = to;
            members[to].push_back(i);
        }
        members[from].clear();
    }
};

// Wydania o tej samej pozycji w LaunchBox, oprócz różnych części gry.
void join_by_launchbox(const std::vector<Release>& all, Groups& groups) {
    std::map<std::pair<std::string, std::int64_t>, Group> entries;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].entry != 0 && !all[i].fixed) {
            entries[{all[i].system, all[i].entry}].push_back(i);
        }
    }
    for (auto& [entry, list] : entries) {
        if (list.size() > kMaxReleases) {
            continue;
        }
        std::ranges::sort(list, {}, [&](std::size_t i) { return rank(all[i]); });
        Group heads;
        for (const std::size_t i : list) {
            const auto same = std::ranges::find_if(heads, [&](std::size_t head) {
                return groups.of[head] == groups.of[i] ||
                       std::ranges::none_of(groups.members[groups.of[head]], [&](std::size_t a) {
                           return std::ranges::any_of(groups.members[groups.of[i]], [&](std::size_t b) {
                               return other_part(all[a], all[b]);
                           });
                       });
            });
            if (same == heads.end()) {
                heads.push_back(i);
            } else {
                groups.join(*same, i);
            }
        }
    }
}

Groups group(const std::vector<Release>& all) {
    Groups groups(all.size());
    std::map<std::pair<std::string, int>, std::size_t> listed;
    std::map<std::string, std::size_t> arcade;
    std::map<std::int64_t, std::size_t> at;
    for (std::size_t i = 0; i < all.size(); ++i) {
        at.emplace(all[i].id, i);
        if (all[i].listed != 0 && !all[i].fixed) {
            groups.join(listed.try_emplace({all[i].system, all[i].listed}, i).first->second, i);
        }
        if (!all[i].arcade.empty() && !all[i].fixed) {
            groups.join(arcade.try_emplace(all[i].arcade, i).first->second, i);
        }
    }
    join_by_launchbox(all, groups);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (const auto target = at.find(all[i].target); target != at.end()) {
            groups.join(target->second, i);
        }
    }
    return groups;
}

struct Game {
    std::int64_t id = 0;
    std::string system;
};

std::expected<Game, ErrorCode> find_game(db::Database& db, std::string_view key) {
    auto s = db.prepare(
        "SELECT g.id, g.system_id FROM game_ext_ids e JOIN games g ON g.id = e.game_id "
        "WHERE e.source = 'emu' AND 'emu:' || e.ext_id = ?1 AND g.source = 'emu' AND g.deleted = 0");
    if (!s || !s->bind_text(1, key)) {
        return std::unexpected(ErrorCode::internal);
    }
    const auto row = s->step();
    if (!row) {
        return std::unexpected(ErrorCode::internal);
    }
    if (!*row) {
        return std::unexpected(ErrorCode::not_found);
    }
    return Game{s->column_int(0), s->column_text(1)};
}

}  // namespace

bool group_releases(db::Database& db, infra::LibraryStore& library, const SystemsCatalog& systems) {
    const auto all = read(db, systems);
    auto up = db.prepare("UPDATE games SET main_id = NULLIF(?2, 0) WHERE id = ?1");
    if (!all || !up) {
        return false;
    }
    std::vector<std::pair<std::int64_t, std::int64_t>> changes;
    std::set<std::int64_t> touched;
    for (const Group& members : group(*all).members) {
        if (members.empty()) {
            continue;
        }
        const Release& first =
            (*all)[*std::ranges::min_element(members, {}, [&](std::size_t i) { return rank((*all)[i]); })];
        for (const std::size_t i : members) {
            const Release& r = (*all)[i];
            const std::int64_t main = r.id == first.id ? 0 : first.id;
            if (main != r.had) {
                changes.emplace_back(r.id, main);
                // Gra z listy zyskuje albo traci wydanie, a z nim regiony i rozmiar.
                touched.insert({main, r.had});
            }
        }
    }
    return std::ranges::all_of(changes,
                               [&](const auto& c) {
                                   return up->reset() && up->bind_int(1, c.first) &&
                                          up->bind_int(2, c.second) && up->step() &&
                                          library.log_game(c.first, c.second != 0);
                               }) &&
           std::ranges::all_of(touched, [&](std::int64_t id) { return library.touch_game(id).has_value(); });
}

std::expected<void, ErrorCode> set_release_fix(db::Database& db, infra::LibraryStore& library,
                                               const SystemsCatalog& systems, std::string_view game_key,
                                               const api::ReleaseFix& fix, std::string_view actor,
                                               std::int64_t now_ms) {
    const auto game = find_game(db, game_key);
    if (!game) {
        return std::unexpected(game.error());
    }
    std::int64_t target = 0;
    if (fix.main) {
        const auto main = find_game(db, *fix.main);
        if (!main) {
            return std::unexpected(main.error());
        }
        if (main->id == game->id || !same_shelf(main->system, game->system)) {
            return std::unexpected(ErrorCode::validation_failed);
        }
        target = main->id;
    }
    auto tx = db.begin();
    auto s = fix.automatic ? db.prepare("DELETE FROM release_fix WHERE game_id = ?1")
                           : db.prepare(
                                 "INSERT OR REPLACE INTO release_fix(game_id, target_id) "
                                 "VALUES(?1, NULLIF(?2, 0))");
    // Poprawka w drugą stronę traci ważność (o grze głównej decydowałby region), a od gry „osobno” odchodzą
    // wszystkie dołączone do niej wydania.
    const std::int64_t alone = !fix.automatic && target == 0 ? 1 : 0;
    auto reverse = db.prepare("DELETE FROM release_fix WHERE target_id = ?2 AND (game_id = ?1 OR ?3 = 1)");
    const std::string detail =
        std::string(game_key) + (fix.automatic ? " auto" : " -> " + fix.main.value_or("osobno"));
    if (!tx || !reverse || !reverse->bind_int(1, target) || !reverse->bind_int(2, game->id) ||
        !reverse->bind_int(3, alone) || !reverse->step() || !s || !s->bind_int(1, game->id) ||
        (!fix.automatic && !s->bind_int(2, target)) || !s->step() || !group_releases(db, library, systems) ||
        !infra::AuditStore(db).record(
            infra::AuditEntry{now_ms, actor, "release.fix", std::nullopt, std::nullopt, detail}) ||
        !tx->commit()) {
        return std::unexpected(ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::emu
