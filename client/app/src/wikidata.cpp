#include "es/api/dto.hpp"
#include "es/cli/app/series_sync.hpp"
#include "es/common/url.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace json = boost::json;

constexpr int kMaxLevels = 5;
constexpr std::string_view kUniverse = " universe";
constexpr std::string_view kPrefixes =
    "PREFIX wdt: <http://www.wikidata.org/prop/direct/> PREFIX wd: <http://www.wikidata.org/entity/> "
    "PREFIX rdfs: <http://www.w3.org/2000/01/rdf-schema#> ";
// Seria, świat albo marka. Firmy, listy, składanki i same gry też bywają wpisane jako „seria” gry.
constexpr std::string_view kKinds =
    " VALUES ?t { wd:Q7058673 wd:Q559618 wd:Q196600 wd:Q3275581 wd:Q18591554 wd:Q431289 wd:Q141546978 "
    "wd:Q130371093 wd:Q4418079 wd:Q7725310 wd:Q78705928 wd:Q24856 wd:Q21198342 wd:Q57663626 wd:Q113115838 } ";
// Część nazw ma tylko etykietę wspólną dla wszystkich języków (`mul`).
constexpr std::string_view kName =
    " OPTIONAL { ?s rdfs:label ?e FILTER(lang(?e) = \"en\") } OPTIONAL { ?s rdfs:label ?m FILTER(lang(?m) = "
    "\"mul\") } BIND(COALESCE(?e, ?m) AS ?n) } ";

using Row = std::map<std::string, std::string, std::less<>>;

std::expected<std::vector<Row>, ArtFail> ask(const ArtSend& send, const std::string& query) {
    net::PublicRequest q;
    q.method = boost::beast::http::verb::post;
    q.url = "https://" + std::string(kWikidataHost) + "/sparql";
    q.content_type = "application/x-www-form-urlencoded";
    q.headers = {{"Accept", "application/sparql-results+json"}};
    q.body = "query=" + common::url_encode(std::string(kPrefixes) + query);
    const auto res = send(q);
    if (!res || res->result_int() != 200) {
        return std::unexpected(ArtFail{});
    }
    boost::system::error_code ec;
    const json::value v = json::parse(res->body(), ec);
    const json::value* rows = ec ? nullptr : v.find_pointer("/results/bindings", ec);
    if (rows == nullptr || !rows->is_array()) {
        return std::unexpected(ArtFail{});
    }
    std::vector<Row> out;
    for (const json::value& r : rows->get_array()) {
        Row row;
        if (const auto* o = r.if_object()) {
            for (const auto& [name, cell] : *o) {
                const auto* value = cell.is_object() ? cell.get_object().if_contains("value") : nullptr;
                if (value != nullptr && value->is_string()) {
                    std::string s(value->get_string());
                    // Adres encji → sam numer.
                    if (s.starts_with("http://www.wikidata.org/")) {
                        s.erase(0, s.rfind('/') + 1);
                    }
                    row.emplace(name, std::move(s));
                }
            }
        }
        out.push_back(std::move(row));
    }
    return out;
}

const std::string& cell(const Row& row, std::string_view name) {
    static const std::string kNone;
    const auto it = row.find(name);
    return it == row.end() ? kNone : it->second;
}

// Numer encji wraca do następnego zapytania.
bool entity(std::string_view s) {
    return s.size() > 1 && s.size() < 16 && s.front() == 'Q' &&
           std::ranges::all_of(s.substr(1), [](char c) { return c >= '0' && c <= '9'; });
}

// „X universe” i „universe of X” to ta sama grupa co „X”.
std::string plain_name(std::string name) {
    constexpr std::string_view kBefore = "universe of ";
    if (name.ends_with(kUniverse)) {
        name.resize(name.size() - kUniverse.size());
    } else if (name.starts_with(kBefore)) {
        name.erase(0, kBefore.size());
    }
    return api::valid_series_name(name) ? name : std::string();
}

struct Link {
    std::string property;
    std::string id;
};
struct Answer {
    std::map<std::string, std::vector<Link>> games;           // `lookup` → serie, światy i marki
    std::map<std::string, std::vector<std::string>> parents;  // encja → encje wyżej
    std::map<std::string, std::string> names;
};

// Para do VALUES; pusta = identyfikator nieznany albo spoza dozwolonych znaków (trafia do treści zapytania).
std::string by_slug(std::string_view slug) {
    const bool ok = !slug.empty() && slug.size() <= 200 && std::ranges::all_of(slug, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
    return ok ? "(wdt:P5794 \"" + std::string(slug) + "\")" : std::string();
}
std::string by_steam(std::string_view id) {
    constexpr std::string_view kSteam = "steam:";
    const auto n = id.starts_with(kSteam) ? id.substr(kSteam.size()) : std::string_view();
    const bool ok =
        !n.empty() && n.size() <= 12 && std::ranges::all_of(n, [](char c) { return c >= '0' && c <= '9'; });
    return ok ? "(wdt:P1733 \"" + std::string(n) + "\")" : std::string();
}

std::string joined(const std::set<std::string>& values) {
    std::string out;
    for (const std::string& v : values) {
        out += v + " ";
    }
    return out;
}

std::expected<Answer, ArtFail> look_up(const ArtSend& send, const std::set<std::string>& lookups) {
    Answer out;
    if (lookups.empty()) {
        return out;
    }
    // sql-lint-allow: zapytanie do Wikidaty; wartości sprawdzone w by_slug i by_steam
    const auto links =
        ask(send, "SELECT DISTINCT ?i ?k ?p ?s ?n WHERE { VALUES (?i ?k) { " + joined(lookups) +
                      "} VALUES ?p { wdt:P179 wdt:P1434 wdt:P8345 } ?g ?i ?k; ?p ?s. ?s wdt:P31 ?t." +
                      std::string(kKinds) + std::string(kName));
    if (!links) {
        return std::unexpected(links.error());
    }
    std::set<std::string> start;
    for (const Row& r : *links) {
        if (const std::string name = plain_name(cell(r, "n")); !name.empty() && entity(cell(r, "s"))) {
            out.games["(wdt:" + cell(r, "i") + " \"" + cell(r, "k") + "\")"].push_back(
                {cell(r, "p"), cell(r, "s")});
            out.names[cell(r, "s")] = name;
            start.insert("wd:" + cell(r, "s"));
        }
    }
    if (start.empty()) {
        return out;
    }
    // sql-lint-allow: zapytanie do Wikidaty; numery sprawdzone w entity
    const auto above =
        ask(send, "SELECT DISTINCT ?a ?s ?n WHERE { VALUES ?f { " + joined(start) +
                      "} VALUES ?p { wdt:P179 wdt:P361 wdt:P8345 } ?f (wdt:P179|wdt:P361|wdt:P8345)* ?a. "
                      "?a ?p ?s. ?s wdt:P31 ?t." +
                      std::string(kKinds) + std::string(kName));
    if (!above) {
        return std::unexpected(above.error());
    }
    std::set<std::string> worlds;
    for (const auto* rows : {&*links, &*above}) {
        for (const Row& r : *rows) {
            if (cell(r, "n").ends_with(kUniverse) && entity(cell(r, "s"))) {
                worlds.insert("wd:" + cell(r, "s"));
            }
        }
    }
    std::set<std::string> companies;
    if (!worlds.empty()) {
        // „Ubisoft universe” to wszystkie gry firmy, a nie świat.
        // sql-lint-allow: zapytanie do Wikidaty; numery sprawdzone w entity
        const auto rows =
            ask(send, "SELECT ?s WHERE { VALUES ?s { " + joined(worlds) +
                          "} VALUES ?l { \"en\" \"mul\" } ?s rdfs:label ?n FILTER(lang(?n) = \"en\") "
                          "BIND(STRLANG(REPLACE(STR(?n), \" universe$\", \"\"), ?l) AS ?c) "
                          "?f rdfs:label ?c. ?x wdt:P123|wdt:P178 ?f. ?x wdt:P31 wd:Q7889 } "
                          "GROUP BY ?s HAVING(COUNT(DISTINCT ?x) >= 20)");
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (const Row& r : *rows) {
            companies.insert(cell(r, "s"));
        }
    }
    for (const Row& r : *above) {
        if (const std::string name = plain_name(cell(r, "n"));
            !name.empty() && !companies.contains(cell(r, "s"))) {
            out.parents[cell(r, "a")].push_back(cell(r, "s"));
            out.names[cell(r, "s")] = name;
        }
    }
    for (auto& [key, of_game] : out.games) {
        std::erase_if(of_game, [&](const Link& l) { return companies.contains(l.id); });
    }
    return out;
}

bool same(const std::string& a, const std::string& b) {
    return title_key(a) == title_key(b);
}

// Najwyżej tyle nazw i bajtów, ile przyjmuje serwer; seria ważniejsza od świata.
void fit(SeriesInfo& info) {
    info.series.resize(std::min(info.series.size(), api::kMaxSeriesNames));
    info.groups.resize(std::min(info.groups.size(), api::kMaxSeriesNames));
    while (!api::valid_series_entry({info.id, info.series, info.groups, 0, false})) {
        auto& list = info.groups.empty() ? info.series : info.groups;
        if (list.empty()) {
            return;
        }
        list.pop_back();
    }
}

}  // namespace

std::expected<SeriesFound, ArtFail> recognise_series(const IgdbQuery& query, const ArtSend& send,
                                                     const std::vector<SeriesGame>& games) {
    SeriesFound out;
    if (query) {
        auto found = find_series(query, games);
        if (!found) {
            return std::unexpected(found.error());
        }
        out = std::move(*found);
    } else {
        for (const SeriesGame& g : games) {
            out.games.emplace_back().id = g.id;
        }
    }
    std::set<std::string> lookups;
    for (const SeriesInfo& g : out.games) {
        for (std::string l : {by_slug(g.slug), by_slug(g.base_slug), by_steam(g.id)}) {
            if (!l.empty()) {
                lookups.insert(std::move(l));
            }
        }
    }
    const auto wiki = look_up(send, lookups);
    out.partial = !wiki;
    if (wiki) {
        // Ta sama seria pod nieco inną nazwą ma zostać jedną: pierwszeństwo ma nazwa z IGDB.
        std::map<std::string, std::string> spelled;
        for (const auto& [child, above] : out.parents) {
            spelled.emplace(title_key(child), child);
            for (const std::string& p : above) {
                spelled.emplace(title_key(p), p);
            }
        }
        for (const SeriesInfo& g : out.games) {
            for (const auto* list : {&g.series, &g.groups}) {
                for (const std::string& n : *list) {
                    spelled.emplace(title_key(n), n);
                }
            }
        }
        const auto name_of = [&](const std::string& id) {
            const std::string& name = wiki->names.at(id);
            return spelled.emplace(title_key(name), name).first->second;
        };
        for (SeriesInfo& g : out.games) {
            const std::vector<Link>* links = nullptr;
            for (const std::string& l : {by_slug(g.slug), by_slug(g.base_slug), by_steam(g.id)}) {
                if (const auto it = wiki->games.find(l); links == nullptr && it != wiki->games.end()) {
                    links = &it->second;
                }
            }
            if (links == nullptr) {
                continue;
            }
            const bool own_series = !g.series.empty();
            std::vector<std::string> level;
            for (const Link& l : *links) {
                const std::string name = name_of(l.id);
                const auto known = [&](const std::vector<std::string>& list) {
                    return std::ranges::any_of(list, [&](const std::string& n) { return same(n, name); });
                };
                if (l.property == "P179") {
                    if (!known(g.series)) {
                        if (own_series) {
                            continue;  // serię podało już IGDB
                        }
                        g.series.push_back(name);
                    }
                } else if (!known(g.groups)) {
                    g.groups.push_back(name);
                }
                level.push_back(l.id);
            }
            std::set<std::string> seen(level.begin(), level.end());
            for (int depth = 0; depth < kMaxLevels && !level.empty(); ++depth) {
                std::vector<std::string> next;
                for (const std::string& child : level) {
                    const auto above = wiki->parents.find(child);
                    if (above == wiki->parents.end()) {
                        continue;
                    }
                    for (const std::string& p : above->second) {
                        add_parent(out.parents, name_of(child), name_of(p));
                        if (seen.insert(p).second) {
                            next.push_back(p);
                        }
                    }
                }
                level = std::move(next);
            }
        }
    }
    for (SeriesInfo& g : out.games) {
        const auto series = g.series;
        drop_ancestors(g.series, series, out.parents);
        std::erase_if(g.groups, [&](const std::string& n) {
            return std::ranges::any_of(series, [&](const std::string& s) { return same(s, n); });
        });
        auto below = g.groups;
        below.insert(below.end(), series.begin(), series.end());
        drop_ancestors(g.groups, below, out.parents);
        fit(g);
    }
    return out;
}

}  // namespace es::cli::app
