#include "es/srv/emu/release_groups.hpp"

#include "es/srv/emu/launchbox.hpp"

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

struct Release {
    std::int64_t id = 0;
    std::int64_t flags = 0;
    std::int64_t had = 0;  // dotychczasowa gra główna, 0 = brak
    std::set<std::string> regions;
};

// Na liście stoi tytuł USA, potem europejski, potem japoński; beta i pirackie wydanie na końcu.
auto rank(const Release& r) {
    static constexpr std::array<std::string_view, 3> kOrder{"USA", "Europe", "Japan"};
    const auto at = std::ranges::find_if(
        kOrder, [&](std::string_view region) { return r.regions.contains(std::string(region)); });
    return std::tuple{r.flags != 0, at - kOrder.begin(), r.id};
}

// Klucz grupy: system i numer z listy; 0 = tytuł spoza listy. Automatów na liście nie ma: łączą się po
// zestawie.
std::optional<std::map<std::pair<std::string, int>, std::vector<Release>>> read(
    db::Database& db, const SystemsCatalog& systems) {
    auto st = db.prepare(
        "SELECT g.id, g.title, g.flags, COALESCE(g.main_id, 0), g.system_id, "
        "COALESCE(v.regions_json, '[]') FROM games g "
        "JOIN rom_variants v ON v.game_id = g.id WHERE g.source = 'emu' AND g.deleted = 0 ORDER BY g.id");
    std::map<std::pair<std::string, int>, std::vector<Release>> out;
    std::int64_t last = 0;
    int game = 0;
    while (st) {
        const auto row = st->step();
        if (!row) {
            break;
        }
        if (!*row) {
            return out;
        }
        const std::string system = st->column_text(4);
        const std::int64_t had = st->column_int(3);
        const bool next = st->column_int(0) != last;
        if (next) {
            last = st->column_int(0);
            const auto titles = systems.releases.find(system);
            const auto at = titles == systems.releases.end()
                                ? decltype(titles->second.end()){}
                                : titles->second.find(launchbox_key(st->column_text(1)));
            game = titles == systems.releases.end() || at == titles->second.end() ? 0 : at->second;
        }
        if (game == 0 && had == 0) {
            continue;
        }
        auto& list = out[{system, game}];
        if (next) {
            list.push_back({last, st->column_int(2), had, {}});
        }
        boost::system::error_code ec;
        const auto regions = boost::json::parse(st->column_text(5), ec);
        if (!ec && regions.is_array()) {
            for (const auto& r : regions.get_array()) {
                if (r.is_string()) {
                    list.back().regions.emplace(r.get_string());
                }
            }
        }
    }
    return std::nullopt;
}

}  // namespace

bool group_releases(db::Database& db, infra::LibraryStore& library, const SystemsCatalog& systems) {
    auto groups = read(db, systems);
    auto up = db.prepare("UPDATE games SET main_id = NULLIF(?2, 0) WHERE id = ?1");
    if (!groups || !up) {
        return false;
    }
    std::vector<std::pair<std::int64_t, std::int64_t>> changes;
    std::set<std::int64_t> touched;
    for (auto& [at, list] : *groups) {
        std::ranges::sort(list, {}, rank);
        for (const Release& r : list) {
            const std::int64_t main = at.second == 0 || r.id == list.front().id ? 0 : list.front().id;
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

}  // namespace es::srv::emu
