#include "es/srv/emu/release_groups.hpp"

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
    std::string title;
    std::int64_t flags = 0;
    std::int64_t had = 0;  // dotychczasowa gra główna, 0 = brak
    std::set<std::string> regions;
    std::vector<int> numbers;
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

constexpr std::size_t kMaxReleases = 64;

// Ten sam kraj z różnymi numerami to dwie części; różne kraje numerują tę samą grę po swojemu.
bool other_part(const Release& a, const Release& b) {
    return a.numbers != b.numbers &&
           (std::ranges::includes(a.regions, b.regions) || std::ranges::includes(b.regions, a.regions));
}

// Na liście stoi tytuł USA, potem europejski, potem japoński; beta i pirackie wydanie na końcu.
auto rank(const Release& r) {
    static constexpr std::array<std::string_view, 3> kOrder{"USA", "Europe", "Japan"};
    const auto at = std::ranges::find_if(
        kOrder, [&](std::string_view region) { return r.regions.contains(std::string(region)); });
    return std::tuple{r.flags != 0, at - kOrder.begin(), r.id};
}

std::optional<std::map<std::pair<std::string, std::int64_t>, std::vector<Release>>> read(db::Database& db) {
    // Automaty mają własne łączenie po zestawie głównym.
    auto st = db.prepare(
        "SELECT g.id, g.title, g.flags, COALESCE(g.main_id, 0), g.system_id, "
        "CASE WHEN s.family = 'arcade' THEN 0 ELSE COALESCE(g.launchbox_id, 0) END, "
        "COALESCE(v.regions_json, '[]') FROM games g JOIN systems s ON s.id = g.system_id "
        "JOIN rom_variants v ON v.game_id = g.id WHERE g.source = 'emu' AND g.deleted = 0 ORDER BY g.id");
    std::map<std::pair<std::string, std::int64_t>, std::vector<Release>> out;
    while (st) {
        const auto row = st->step();
        if (!row) {
            break;
        }
        if (!*row) {
            return out;
        }
        const std::int64_t entry = st->column_int(5);
        const std::int64_t had = st->column_int(3);
        if (entry == 0 && had == 0) {
            continue;
        }
        auto& list = out[{st->column_text(4), entry}];
        if (list.empty() || list.back().id != st->column_int(0)) {
            list.push_back({st->column_int(0), st->column_text(1), st->column_int(2), had, {}, {}});
            list.back().numbers = numbers_of(list.back().title);
        }
        boost::system::error_code ec;
        const auto regions = boost::json::parse(st->column_text(6), ec);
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

bool group_releases(db::Database& db, infra::LibraryStore& library) {
    auto groups = read(db);
    auto up = db.prepare("UPDATE games SET main_id = NULLIF(?2, 0) WHERE id = ?1");
    if (!groups || !up) {
        return false;
    }
    std::vector<std::pair<std::int64_t, std::int64_t>> changes;
    for (auto& [at, list] : *groups) {
        // Gra ma najwyżej kilka wydań; setki pod jednym numerem to uszkodzone dane LaunchBox.
        const bool usable = at.second != 0 && list.size() <= kMaxReleases;
        std::ranges::sort(list, {}, rank);
        std::vector<std::vector<const Release*>> games;
        for (const Release& r : list) {
            const auto same = std::ranges::find_if(games, [&](const auto& g) {
                return usable && std::ranges::none_of(g, [&](const Release* o) { return other_part(r, *o); });
            });
            if (same == games.end()) {
                games.push_back({&r});
            } else {
                same->push_back(&r);
            }
        }
        for (const auto& g : games) {
            for (const Release* r : g) {
                if (const std::int64_t main = r == g.front() ? 0 : g.front()->id; main != r->had) {
                    changes.emplace_back(r->id, main);
                }
            }
        }
    }
    return std::ranges::all_of(changes, [&](const auto& c) {
        return up->reset() && up->bind_int(1, c.first) && up->bind_int(2, c.second) && up->step() &&
               library.log_game(c.first, c.second != 0);
    });
}

}  // namespace es::srv::emu
