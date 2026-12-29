#include "es/catalog/igdb.hpp"

#include "es/api/dto.hpp"
#include "es/common/url.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <future>
#include <initializer_list>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <thread>
#include <utility>

namespace es::catalog {

namespace {

namespace json = boost::json;
using Clock = std::chrono::steady_clock;
using Ids = std::set<std::int64_t>;

constexpr int kMaxLevels = 5;  // serie nad serią gry
constexpr std::string_view kGameFields =
    "id,slug,name,alternative_names.name,platforms,collections,franchises,franchise,first_release_date,"
    "version_parent,game_type";

constexpr std::chrono::milliseconds kInterval{350};  // limit IGDB: 4 zapytania na sekundę

// Wspólny odstęp zapytań: grafiki i serie używają jednego klucza.
void wait_turn() {
    static std::mutex mutex;
    static Clock::time_point next;
    Clock::time_point mine;
    {
        const std::scoped_lock lock(mutex);
        mine = std::max(next, Clock::now());
        next = mine + kInterval;
    }
    std::this_thread::sleep_until(mine);
}

ArtFail failure(const net::NetResult<net::Response>& res) {
    if (res && res->result_int() == 429) {
        return {ArtFail::Why::limited, std::chrono::seconds(60)};
    }
    return {};
}

class Session {
public:
    Session(const storage::SecretValue& key, ArtSend send) : send_(std::move(send)) {
        const std::string_view k = key.reveal();
        const auto colon = k.find(':');
        id_ = std::string(k.substr(0, colon));
        secret_ =
            storage::SecretValue(std::string(colon == std::string_view::npos ? "" : k.substr(colon + 1)));
    }

    std::expected<json::array, ArtFail> query(std::string_view endpoint, const std::string& body) {
        for (int attempt = 0;; ++attempt) {
            const auto bearer = token(attempt > 0);
            if (!bearer) {
                return std::unexpected(bearer.error());
            }
            net::PublicRequest q;
            q.method = boost::beast::http::verb::post;
            q.url = "https://api.igdb.com/v4/" + std::string(endpoint);
            q.headers = {{"Client-ID", id_}, {"Authorization", "Bearer " + *bearer}};
            q.body = body;
            q.content_type = "text/plain";
            wait_turn();
            const auto res = send_(q);
            if (res && res->result_int() == 401 && attempt == 0) {
                continue;  // token unieważniony przed czasem
            }
            if (res && (res->result_int() == 401 || res->result_int() == 403)) {
                return std::unexpected(ArtFail{ArtFail::Why::rejected, {}});
            }
            if (!res || res->result_int() != 200) {
                return std::unexpected(failure(res));
            }
            boost::system::error_code ec;
            auto v = json::parse(res->body(), ec);
            if (ec || !v.is_array()) {
                return std::unexpected(ArtFail{});
            }
            return std::move(v.get_array());
        }
    }

private:
    std::expected<std::string, ArtFail> token(bool renew) {
        const std::scoped_lock lock(mutex_);
        if (!renew && !token_.empty() && Clock::now() < expires_) {
            return std::string(token_.reveal());
        }
        net::PublicRequest q;
        q.method = boost::beast::http::verb::post;
        q.url = "https://id.twitch.tv/oauth2/token";
        q.content_type = "application/x-www-form-urlencoded";
        q.body = "client_id=" + common::url_encode(id_) +
                 "&client_secret=" + common::url_encode(std::string(secret_.reveal())) +
                 "&grant_type=client_credentials";
        const auto res = send_(q);
        if (res && (res->result_int() == 400 || res->result_int() == 401 || res->result_int() == 403)) {
            return std::unexpected(ArtFail{ArtFail::Why::rejected, {}});
        }
        if (!res || res->result_int() != 200) {
            return std::unexpected(failure(res));
        }
        boost::system::error_code ec;
        const auto v = json::parse(res->body(), ec);
        const auto* o = ec ? nullptr : v.if_object();
        const auto* t = o == nullptr ? nullptr : o->if_contains("access_token");
        const auto* s = o == nullptr ? nullptr : o->if_contains("expires_in");
        // Token trafia do nagłówka: tylko widoczne znaki ASCII.
        if (t == nullptr || !t->is_string() || t->get_string().empty() ||
            !std::ranges::all_of(t->get_string(), [](char c) { return c > ' ' && c < '\x7F'; })) {
            return std::unexpected(ArtFail{});
        }
        const std::int64_t seconds = s != nullptr && s->is_int64() ? s->get_int64() : 3600;
        token_ = storage::SecretValue(std::string(t->get_string()));
        expires_ =
            Clock::now() + std::chrono::seconds(std::clamp<std::int64_t>(seconds, 120, 7'776'000) - 60);
        return std::string(token_.reveal());
    }

    ArtSend send_;
    std::string id_;
    storage::SecretValue secret_;
    std::mutex mutex_;
    storage::SecretValue token_;
    Clock::time_point expires_;
};

std::int64_t number(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_int64() ? v->get_int64() : 0;
}

std::string text(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string();
}

std::vector<std::int64_t> numbers(const json::object& o, std::string_view field) {
    std::vector<std::int64_t> out;
    const auto* v = o.if_contains(field);
    if (v != nullptr && v->is_array()) {
        for (const json::value& i : v->get_array()) {
            if (i.is_int64()) {
                out.push_back(i.get_int64());
            }
        }
    }
    return out;
}

std::vector<std::int64_t> franchises(const json::object& o) {
    auto out = numbers(o, "franchises");
    if (const auto main = number(o, "franchise"); main != 0) {
        std::erase(out, main);
        out.insert(out.begin(), main);
    }
    return out;
}

std::string join(std::span<const std::int64_t> ids) {
    std::string out;
    for (const std::int64_t id : ids) {
        out += (out.empty() ? "" : ",") + std::to_string(id);
    }
    return out;
}

std::string concat(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const std::string_view p : parts) {
        out += p;
    }
    return out;
}

using Rows = std::map<std::int64_t, json::object>;

// Wiersze o podanych numerach, po 100 na zapytanie.
std::expected<Rows, ArtFail> by_id(const IgdbQuery& query, std::string_view endpoint, std::string_view fields,
                                   const Ids& ids) {
    Rows out;
    const std::vector<std::int64_t> all(ids.begin(), ids.end());
    for (std::size_t i = 0; i < all.size(); i += 100) {
        const auto part = std::span(all).subspan(i, std::min<std::size_t>(100, all.size() - i));
        auto rows =
            query(endpoint, concat({"fields ", fields, "; where id = (", join(part), "); limit 100;"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (json::value& r : *rows) {
            if (auto* o = r.if_object()) {
                const std::int64_t id = number(*o, "id");
                out.insert_or_assign(id, std::move(*o));
            }
        }
    }
    return out;
}

bool same_title(const std::vector<std::string>& keys, const json::object& row) {
    if (std::ranges::contains(keys, title_key(text(row, "name")))) {
        return true;
    }
    const auto* alt = row.if_contains("alternative_names");
    return alt != nullptr && alt->is_array() &&
           std::ranges::any_of(alt->get_array(), [&](const json::value& v) {
               return v.is_object() && std::ranges::contains(keys, title_key(text(v.get_object(), "name")));
           });
}

std::optional<int> year_of_release(std::int64_t seconds) {
    if (seconds == 0 || std::abs(seconds / 86400) > 60'000) {  // ±164 lata
        return std::nullopt;
    }
    const auto day =
        std::chrono::floor<std::chrono::days>(std::chrono::sys_seconds{std::chrono::seconds(seconds)});
    return static_cast<int>(std::chrono::year_month_day(day).year());
}

std::vector<std::string> names_of(const SeriesGame& game) {
    auto out = title_names(game.title);
    out.insert(out.end(), game.others.begin(), game.others.end());
    return out;
}

// Wydanie japońskie bywa tylko pod osobnym numerem Famicoma albo Super Famicoma.
bool on_platform(const json::object& row, int platform) {
    const auto all = numbers(row, "platforms");
    return std::ranges::contains(all, platform) || (platform == 18 && std::ranges::contains(all, 99)) ||
           (platform == 19 && std::ranges::contains(all, 58));
}

// Podobieństwo pisowni dwóch kluczy tytułu (Dice na parach liter, jak w starym EmuStart). Inne liczby to inna
// część serii, a pary bajtów pisma niełacińskiego nic nie mówią: wtedy 0.
double similarity(const std::string& a, const std::string& b) {
    const auto digits = [](const std::string& key) {
        std::string out;
        std::ranges::copy_if(key, std::back_inserter(out), [](char c) { return c >= '0' && c <= '9'; });
        return out;
    };
    const auto latin = [](const std::string& key) {
        return key.size() > 4 && std::ranges::all_of(key, [](char c) { return c > 0; });
    };
    if (!latin(a) || !latin(b) || digits(a) != digits(b)) {
        return 0;
    }
    const auto pairs = [](const std::string& key) {
        std::set<std::string> out;
        for (std::size_t i = 0; i + 1 < key.size(); ++i) {
            out.insert(key.substr(i, 2));
        }
        return out;
    };
    const auto pa = pairs(a);
    const auto pb = pairs(b);
    const auto same = std::ranges::count_if(pa, [&](const std::string& p) { return pb.contains(p); });
    return 2.0 * static_cast<double>(same) / static_cast<double>(pa.size() + pb.size());
}

double similarity(const std::vector<std::string>& keys, const json::object& row) {
    std::vector<std::string> names{title_key(text(row, "name"))};
    if (const auto* alt = row.if_contains("alternative_names"); alt != nullptr && alt->is_array()) {
        for (const json::value& v : alt->get_array()) {
            if (v.is_object()) {
                names.push_back(title_key(text(v.get_object(), "name")));
            }
        }
    }
    double best = 0;
    for (const std::string& key : keys) {
        for (const std::string& name : names) {
            best = std::max(best, similarity(key, name));
        }
    }
    return best;
}

constexpr double kSimilar = 0.80;  // próg starego EmuStart

// Gra o tym samym tytule: najpierw zgodna platforma, potem nie mod ani fork, gra główna, wcześniejsze
// wydanie. `similar`: bez dokładnego tytułu wystarcza podobny, ale tylko na tej samej platformie.
std::optional<json::object> pick(const SeriesGame& game, const json::array& rows, bool similar) {
    std::vector<std::string> keys;
    for (const std::string& name : names_of(game)) {
        if (auto key = title_key(name); !key.empty()) {
            keys.push_back(std::move(key));
        }
    }
    const auto platform = igdb_platform(game.system);
    std::vector<const json::object*> found;
    for (const json::value& v : rows) {
        if (const auto* o = v.if_object(); o != nullptr && same_title(keys, *o)) {
            found.push_back(o);
        }
    }
    if (found.empty() && similar && platform) {
        double best = kSimilar;
        for (const json::value& v : rows) {
            const auto* o = v.if_object();
            if (o == nullptr || !on_platform(*o, *platform)) {
                continue;
            }
            const double score = similarity(keys, *o);
            if (score > best) {
                found.clear();
            }
            if (score >= best) {
                best = score;
                found.push_back(o);
            }
        }
    }
    const auto prefer = [&found](const auto& keep) {
        if (std::ranges::any_of(found, keep)) {
            std::erase_if(found, [&](const json::object* o) { return !keep(o); });
        }
    };
    if (platform) {
        prefer([&](const json::object* o) { return on_platform(*o, *platform); });
    }
    prefer(
        [](const json::object* o) { return number(*o, "game_type") != 5 && number(*o, "game_type") != 12; });
    prefer([](const json::object* o) { return number(*o, "game_type") == 0; });
    if (found.empty()) {
        return std::nullopt;
    }
    return **std::ranges::min_element(found, {}, [](const json::object* o) {
        const auto date = number(*o, "first_release_date");
        return date != 0 ? date : std::numeric_limits<std::int64_t>::max();
    });
}

// „Legend of Zelda, The - X (USA)” → „The Legend of Zelda - X”, bez znaków kończących napis w zapytaniu.
std::string plain_title(std::string title) {
    if (const auto tag = title.find_first_of("(["); tag != std::string::npos && tag > 0) {
        title.resize(tag);
    }
    for (const std::string_view article : {", The", ", A", ", An"}) {
        const auto at = title.find(article);
        const auto end = at + article.size();
        if (at != std::string::npos && (end == title.size() || title[end] == ' ' || title[end] == ':')) {
            title = std::string(article.substr(2)) + " " + title.substr(0, at) + title.substr(end);
            break;
        }
    }
    std::ranges::replace_if(title, [](char c) { return c == '"' || c == '\\' || c == ';'; }, ' ');
    title.erase(title.find_last_not_of(' ') + 1);
    return title;
}

// Fraza dla wyszukiwarki, nie do porównania.
std::string phrase(std::string title) {
    title = plain_title(std::move(title));
    for (std::size_t at = 0; (at = title.find(" - ", at)) != std::string::npos;) {
        title.replace(at, 3, " ");
    }
    return title;
}

// Zapis z IGDB: „The Legend of Zelda: X”.
std::string igdb_title(std::string title) {
    title = plain_title(std::move(title));
    if (const auto at = title.find(" - "); at != std::string::npos) {
        title.replace(at, 3, ": ");
    }
    return title;
}

// Gry ze sklepu po numerze: {klucz gry → wiersz IGDB}. Źródło w IGDB: 1 = Steam, 5 = GOG.
std::expected<std::map<std::string, json::object>, ArtFail> by_store(const IgdbQuery& query,
                                                                     const std::vector<SeriesGame>& games) {
    std::vector<std::string> uids;
    for (const SeriesGame& g : games) {
        const auto colon = g.id.find(':');
        const std::string uid = g.id.substr(colon + 1);
        if ((g.id.starts_with("steam:") || g.id.starts_with("gog:")) && !uid.empty() &&
            std::ranges::all_of(uid, [](char c) { return c >= '0' && c <= '9'; })) {
            uids.push_back(uid);
        }
    }
    std::map<std::string, std::int64_t> links;
    // Po 10: ten sam numer bywa w wielu sklepach, a odpowiedź ma najwyżej 500 wierszy.
    for (std::size_t i = 0; i < uids.size(); i += 10) {
        std::string list;
        for (std::size_t k = i; k < std::min(uids.size(), i + 10); ++k) {
            list += (list.empty() ? "\"" : ",\"") + uids[k] + "\"";
        }
        const auto rows = query(
            "external_games",
            concat({"fields uid,game,external_game_source,category; where uid = (", list, "); limit 500;"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (const json::value& r : *rows) {
            const auto* o = r.if_object();
            if (o == nullptr) {
                continue;
            }
            const auto source = number(*o, "external_game_source") != 0 ? number(*o, "external_game_source")
                                                                        : number(*o, "category");
            if ((source == 1 || source == 5) && number(*o, "game") != 0) {
                links[(source == 1 ? "steam:" : "gog:") + text(*o, "uid")] = number(*o, "game");
            }
        }
    }
    Ids ids;
    for (const auto& [key, id] : links) {
        ids.insert(id);
    }
    const auto rows = by_id(query, "games", kGameFields, ids);
    if (!rows) {
        return std::unexpected(rows.error());
    }
    std::map<std::string, json::object> out;
    for (const auto& [key, id] : links) {
        if (const auto it = rows->find(id); it != rows->end()) {
            out.emplace(key, it->second);
        }
    }
    return out;
}

}  // namespace

IgdbQuery igdb(const storage::SecretValue& key, const ArtSend& send) {
    return [session = std::make_shared<Session>(key, send)](
               std::string_view endpoint, const std::string& body) { return session->query(endpoint, body); };
}

ArtProviderClient igdb_art(const IgdbQuery& query) {
    ArtProviderClient out;
    out.provider = api::ArtProvider::igdb;
    out.interval = kInterval;
    out.kinds = {api::MediaKind::cover, api::MediaKind::hero};
    out.search = [query](const ArtGame& game) -> std::expected<std::vector<ArtCandidate>, ArtFail> {
        const auto rows = query("games", concat({"search \"", phrase(game.title),
                                                 "\"; fields id,name,first_release_date; limit 20;"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        std::vector<ArtCandidate> found;
        for (const json::value& v : *rows) {
            const auto* o = v.if_object();
            if (o != nullptr && number(*o, "id") > 0 && !text(*o, "name").empty()) {
                found.push_back({std::to_string(number(*o, "id")), text(*o, "name"),
                                 year_of_release(number(*o, "first_release_date"))});
            }
        }
        return found;
    };
    out.identify = [query, search = out.search](
                       const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        if (!game.steam_app.empty()) {
            const std::string key = "steam:" + game.steam_app;
            const auto rows = by_store(query, {{key, game.title, ""}});
            if (!rows) {
                return std::unexpected(rows.error());
            }
            if (const auto it = rows->find(key); it != rows->end()) {
                return std::to_string(number(it->second, "id"));
            }
        }
        const auto found = search(game);
        if (!found) {
            return std::unexpected(found.error());
        }
        return pick_game(game, *found);
    };
    out.art = [query](const std::string& id, const ArtAsk& ask) -> std::expected<ArtPage, ArtFail> {
        ArtPage page;
        const bool cover = ask.kind == api::MediaKind::cover;
        if (ask.animated || (!cover && ask.kind != api::MediaKind::hero) || id.empty() ||
            !std::ranges::all_of(id, [](char c) { return c >= '0' && c <= '9'; })) {
            return page;
        }
        constexpr int kLimit = 50;
        const auto rows = query(cover ? "covers" : "artworks",
                                concat({"fields image_id,width,height; where game = ", id,
                                        "; limit 50; offset ", std::to_string(ask.page * kLimit), ";"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (const json::value& v : *rows) {
            const auto* o = v.if_object();
            const std::string image = o == nullptr ? "" : text(*o, "image_id");
            if (image.empty()) {
                continue;
            }
            const auto side = [&](std::string_view field) {
                return static_cast<int>(std::clamp<std::int64_t>(number(*o, field), 0, 16384));
            };
            page.items.push_back({concat({cover ? "t_cover_big_2x/" : "t_1080p/", image, ".jpg"}),
                                  concat({cover ? "t_cover_big/" : "t_screenshot_med/", image, ".jpg"}),
                                  side("width"),
                                  side("height"),
                                  {}});
        }
        page.more = rows->size() >= kLimit;
        return page;
    };
    return out;
}

std::optional<int> igdb_platform(std::string_view system) {
    static constexpr std::array<std::pair<std::string_view, int>, 63> kPlatforms{{{"", 6},
                                                                                  {"psx", 7},
                                                                                  {"ps2", 8},
                                                                                  {"ps3", 9},
                                                                                  {"ps4", 48},
                                                                                  {"psp", 38},
                                                                                  {"psvita", 46},
                                                                                  {"nes", 18},
                                                                                  {"fds", 51},
                                                                                  {"snes", 19},
                                                                                  {"snesmsu1", 19},
                                                                                  {"n64", 4},
                                                                                  {"gb", 33},
                                                                                  {"gbc", 22},
                                                                                  {"gba", 24},
                                                                                  {"nds", 20},
                                                                                  {"n3ds", 37},
                                                                                  {"switch", 130},
                                                                                  {"gamecube", 21},
                                                                                  {"wii", 5},
                                                                                  {"wiiu", 41},
                                                                                  {"mastersystem", 64},
                                                                                  {"megadrive", 29},
                                                                                  {"gamegear", 35},
                                                                                  {"sega32x", 30},
                                                                                  {"segacd", 78},
                                                                                  {"saturn", 32},
                                                                                  {"dreamcast", 23},
                                                                                  {"pcengine", 86},
                                                                                  {"pc98", 149},
                                                                                  {"atari2600", 59},
                                                                                  {"atari5200", 66},
                                                                                  {"atari7800", 60},
                                                                                  {"atarijaguar", 62},
                                                                                  {"lynx", 61},
                                                                                  {"3do", 50},
                                                                                  {"amiga", 16},
                                                                                  {"amigawhdgames", 16},
                                                                                  {"c64", 15},
                                                                                  {"msx", 27},
                                                                                  {"msx2", 53},
                                                                                  {"ngp", 119},
                                                                                  {"xbox", 11},
                                                                                  {"xbox360", 12},
                                                                                  {"mame", 52},
                                                                                  {"zxspectrum", 26},
                                                                                  {"atarist", 63},
                                                                                  {"atari800", 65},
                                                                                  {"colecovision", 68},
                                                                                  {"intellivision", 67},
                                                                                  {"vic20", 71},
                                                                                  {"virtualboy", 87},
                                                                                  {"wswan", 57},
                                                                                  {"wswanc", 123},
                                                                                  {"ngpc", 120},
                                                                                  {"pico", 339},
                                                                                  {"satellaview", 306},
                                                                                  {"sufami", 58},
                                                                                  {"pokemini", 166},
                                                                                  {"n64dd", 416},
                                                                                  {"gameandwatch", 307},
                                                                                  {"channelf", 127},
                                                                                  {"amigawhddemos", 16}}};
    if (system == "fbneo") {
        system = "mame";
    }
    const auto it = std::ranges::find(kPlatforms, system, &std::pair<std::string_view, int>::first);
    return it == kPlatforms.end() ? std::nullopt : std::optional(it->second);
}

// Serie nad `names`, najwyżej kMaxAbove + 1: dane z serwera mogą mieć łańcuch dowolnej długości.
constexpr std::size_t kMaxAbove = 32;

static std::vector<std::string> all_above(const std::vector<std::string>& names,
                                          const SeriesParents& parents) {
    std::vector<std::string> above;
    const auto climb = [&](const std::string& name) {
        if (const auto it = parents.find(name); it != parents.end()) {
            for (const std::string& p : it->second) {
                if (above.size() <= kMaxAbove && !std::ranges::contains(above, p)) {
                    above.push_back(p);
                }
            }
        }
    };
    std::ranges::for_each(names, climb);
    for (std::size_t i = 0; i < above.size(); ++i) {
        climb(std::string(above[i]));  // kopia: `above` rośnie w trakcie
    }
    return above;
}

void add_parent(SeriesParents& parents, const std::string& child, const std::string& parent) {
    if (title_key(child) == title_key(parent)) {
        return;
    }
    const auto above = all_above({parent}, parents);
    if (above.size() >= kMaxAbove || std::ranges::contains(above, child)) {
        return;
    }
    if (auto& own = parents[child]; !std::ranges::contains(own, parent)) {
        own.push_back(parent);
    }
}

std::vector<api::GameSeries> parent_entries(const SeriesParents& found, SeriesParents& known) {
    std::vector<api::GameSeries> out;
    for (const auto& [child, above] : found) {
        for (const std::string& p : above) {
            add_parent(known, child, p);
        }
        const auto it = known.find(child);
        if (it == known.end()) {
            continue;  // tylko zapętlenia
        }
        std::vector<std::string> names = it->second;
        names.resize(std::min(names.size(), api::kMaxSeriesNames));
        api::GameSeries e{std::string(api::kSeriesTarget) + child, std::move(names), {}, 0, false};
        while (!e.series->empty() && !api::valid_series_entry(e)) {
            e.series->pop_back();
        }
        out.push_back(std::move(e));
    }
    return out;
}

api::GameSeries series_entry(const SeriesInfo& game) {
    constexpr std::int64_t kMaxRelease = 100'000'000'000;
    const bool known = game.order >= -kMaxRelease && game.order <= kMaxRelease;
    return {game.id, game.series, game.groups, known ? game.order : 0, false};
}

void drop_ancestors(std::vector<std::string>& names, const std::vector<std::string>& below,
                    const SeriesParents& parents) {
    const auto above = all_above(below, parents);
    std::erase_if(names, [&](const std::string& n) {
        return std::ranges::any_of(above, [&](const std::string& a) { return title_key(a) == title_key(n); });
    });
}

static std::expected<void, ArtFail> search_titles(
    const IgdbQuery& query, const std::map<std::string, std::vector<const SeriesGame*>>& searches,
    std::map<std::string, json::object>& found) {
    constexpr std::size_t kAtOnce = 4;  // IGDB pozwala na 8 otwartych zapytań
    for (auto it = searches.begin(); it != searches.end();) {
        std::vector<std::pair<const std::vector<const SeriesGame*>*,
                              std::future<std::expected<json::array, ArtFail>>>>
            answers;
        for (; it != searches.end() && answers.size() < kAtOnce; ++it) {
            answers.emplace_back(&it->second, std::async(std::launch::async, [&query, &title = it->first] {
                return query("games",
                             concat({"search \"", title, "\"; fields ", kGameFields, "; limit 50;"}));
            }));
        }
        for (auto& [wanted, answer] : answers) {
            const auto rows = answer.get();
            if (!rows) {
                return std::unexpected(rows.error());
            }
            for (const SeriesGame* g : *wanted) {
                if (auto best = pick(*g, *rows, true)) {
                    found.emplace(g->id, std::move(*best));
                }
            }
        }
    }
    return {};
}

std::expected<SeriesFound, ArtFail> find_series(const IgdbQuery& query,
                                                const std::vector<SeriesGame>& games) {
    auto known = by_store(query, games);
    if (!known) {
        return std::unexpected(known.error());
    }
    std::map<std::string, json::object>& found = *known;
    std::vector<const SeriesGame*> by_title;
    for (const SeriesGame& g : games) {
        if (!found.contains(g.id) && !phrase(g.title).empty()) {
            by_title.push_back(&g);
        }
    }
    // Najpierw dokładne nazwy, wszystkie w jednym zapytaniu. Porównanie bez względu na wielkość liter (`~`)
    // trwa w IGDB kilka sekund, więc inna pisownia zostaje dla wyszukiwarki.
    if (!by_title.empty()) {
        std::set<std::string> titles;
        for (const SeriesGame* g : by_title) {
            for (const std::string& name : names_of(*g)) {
                titles.insert({plain_title(name), phrase(name), igdb_title(name)});
            }
        }
        std::string list;
        for (const std::string& t : titles) {
            list += concat({list.empty() ? "\"" : ",\"", t, "\""});
        }
        // sql-lint-allow: zapytanie do IGDB; tytuły bez cudzysłowów z plain_title
        const auto rows = query("games", concat({"fields ", kGameFields, "; where name = (", list,
                                                 ") | alternative_names.name = (", list, "); limit 500;"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (const SeriesGame* g : by_title) {
            if (auto best = pick(*g, *rows, false)) {
                found.emplace(g->id, std::move(*best));
            }
        }
    }
    // Reszta przez wyszukiwarkę; ona przyjmuje po jednym tytule. Ta sama gra bywa na kilku platformach. Na
    // końcu sam początek tytułu: podtytuł w innej pisowni potrafi ukryć grę przed wyszukiwarką.
    for (const bool start_only : {false, true}) {
        std::map<std::string, std::vector<const SeriesGame*>> searches;
        for (const SeriesGame* g : by_title) {
            if (found.contains(g->id)) {
                continue;
            }
            for (std::string name : names_of(*g)) {
                if (start_only) {
                    name = plain_title(std::move(name));
                    const auto cut = std::min(name.find(" - "), name.find(": "));
                    if (cut == std::string::npos || cut < 3) {
                        continue;
                    }
                    name.resize(cut);
                }
                if (auto words = phrase(std::move(name)); !words.empty()) {
                    searches[std::move(words)].push_back(g);
                }
            }
        }
        if (auto r = search_titles(query, searches, found); !r) {
            return std::unexpected(r.error());
        }
    }

    Ids ids;
    Ids parent_ids;
    for (const auto& [key, row] : found) {
        ids.insert(number(row, "id"));
        if (const auto p = number(row, "version_parent"); p != 0) {
            parent_ids.insert(p);
        }
    }
    const auto parents =
        by_id(query, "games", "id,slug,first_release_date,collections,franchises,franchise", parent_ids);
    if (!parents) {
        return std::unexpected(parents.error());
    }
    // Remake nie wskazuje oryginału: listę wydań trzyma oryginał, więc pytanie idzie odwrotnie.
    std::map<std::int64_t, std::int64_t> original;
    const std::vector<std::int64_t> all(ids.begin(), ids.end());
    constexpr std::array<std::string_view, 4> kCopies{"remakes", "remasters", "expanded_games", "ports"};
    for (std::size_t i = 0; i < all.size(); i += 50) {
        const std::string list = join(std::span(all).subspan(i, std::min<std::size_t>(50, all.size() - i)));
        std::string where;
        for (const std::string_view field : kCopies) {
            where += (where.empty() ? "" : " | ") + std::string(field) + " = (" + list + ")";
        }
        const auto rows = query(
            "games", concat({"fields id,first_release_date,remakes,remasters,expanded_games,ports; where ",
                             where, "; limit 500;"}));
        if (!rows) {
            return std::unexpected(rows.error());
        }
        for (const json::value& r : *rows) {
            const auto* o = r.if_object();
            const auto date = o == nullptr ? 0 : number(*o, "first_release_date");
            if (date == 0) {
                continue;
            }
            for (const std::string_view field : kCopies) {
                for (const std::int64_t copy : numbers(*o, field)) {
                    const auto [it, added] = original.emplace(copy, date);
                    it->second = std::min(it->second, date);
                }
            }
        }
    }

    // Edycja (GOTY, Director's Cut) bez własnej serii bierze ją z gry bazowej.
    const auto inherited = [&](const json::object& row, const auto& read) {
        auto own = read(row);
        const auto parent = parents->find(number(row, "version_parent"));
        return own.empty() && parent != parents->end() ? read(parent->second) : own;
    };
    const auto collections = [](const json::object& o) { return numbers(o, "collections"); };
    Ids collection_ids;
    Ids franchise_ids;
    for (const auto& [key, row] : found) {
        collection_ids.insert_range(inherited(row, collections));
        franchise_ids.insert_range(inherited(row, franchises));
    }
    const auto collection_rows = by_id(query, "collections", "id,name,games", collection_ids);
    if (!collection_rows) {
        return std::unexpected(collection_rows.error());
    }
    const auto franchise_rows = by_id(query, "franchises", "id,name", franchise_ids);
    if (!franchise_rows) {
        return std::unexpected(franchise_rows.error());
    }

    SeriesFound out;
    const auto name_of = [](const Rows& rows, std::int64_t id) {
        const auto it = rows.find(id);
        std::string name = it == rows.end() ? std::string() : text(it->second, "name");
        return api::valid_series_name(name) ? name : std::string();
    };
    // Związki kolekcji, poziom po poziomie.
    Ids seen = collection_ids;
    Ids level = collection_ids;
    std::map<std::int64_t, std::string> names;
    for (const std::int64_t id : collection_ids) {
        names[id] = name_of(*collection_rows, id);
    }
    for (int depth = 0; depth < kMaxLevels && !level.empty(); ++depth) {
        Ids next;
        const std::vector<std::int64_t> ask(level.begin(), level.end());
        for (std::size_t i = 0; i < ask.size(); i += 100) {
            const std::string list =
                join(std::span(ask).subspan(i, std::min<std::size_t>(100, ask.size() - i)));
            const auto rows =
                query("collection_relations", concat({"fields child_collection,parent_collection.name; where "
                                                      "child_collection = (",
                                                      list, "); limit 500;"}));
            if (!rows) {
                return std::unexpected(rows.error());
            }
            for (const json::value& r : *rows) {
                const auto* o = r.if_object();
                const auto* parent = o == nullptr ? nullptr : o->if_contains("parent_collection");
                if (parent == nullptr || !parent->is_object()) {
                    continue;
                }
                const std::int64_t id = number(parent->get_object(), "id");
                const std::string name = text(parent->get_object(), "name");
                const auto child = names.find(number(*o, "child_collection"));
                if (id == 0 || child == names.end() || child->second.empty() ||
                    !api::valid_series_name(name)) {
                    continue;
                }
                names.emplace(id, name);
                add_parent(out.parents, child->second, name);
                if (seen.insert(id).second) {
                    next.insert(id);
                }
            }
        }
        level = std::move(next);
    }

    // Gry kolekcji; jednoelementowa zostawiłaby grę samą.
    std::map<std::int64_t, Ids> members;
    for (const auto& [id, row] : *collection_rows) {
        const auto all_games = numbers(row, "games");
        if (all_games.size() >= 2 && !names[id].empty()) {
            members[id] = Ids(all_games.begin(), all_games.end());
        }
    }
    const auto add_name = [](std::vector<std::string>& to, const std::string& name) {
        if (!name.empty() &&
            std::ranges::none_of(to, [&](const std::string& n) { return title_key(n) == title_key(name); })) {
            to.push_back(name);
        }
    };
    out.games.reserve(games.size());
    for (const SeriesGame& g : games) {
        SeriesInfo info;
        info.id = g.id;
        if (const auto it = found.find(g.id); it != found.end()) {
            const json::object& row = it->second;
            const auto parent = parents->find(number(row, "version_parent"));
            info.slug = text(row, "slug");
            info.base_slug = parent == parents->end() ? std::string() : text(parent->second, "slug");
            std::vector<std::int64_t> own = inherited(row, collections);
            std::erase_if(own, [&](std::int64_t id) { return !members.contains(id); });
            std::ranges::sort(own, {}, [&](std::int64_t id) { return std::pair(members[id].size(), id); });
            for (std::size_t i = 0; i < own.size(); ++i) {
                add_name(info.series, names[own[i]]);
                for (std::size_t k = i + 1; k < own.size(); ++k) {
                    if (members[own[i]].size() < members[own[k]].size() &&
                        std::ranges::includes(members[own[k]], members[own[i]])) {
                        add_parent(out.parents, names[own[i]], names[own[k]]);
                    }
                }
            }
            for (const std::int64_t id : inherited(row, franchises)) {
                add_name(info.groups, name_of(*franchise_rows, id));
            }
            const auto first = original.find(number(row, "id"));
            const auto base = parent == parents->end() ? 0 : number(parent->second, "first_release_date");
            info.order = first != original.end() ? first->second
                         : base != 0             ? base
                                                 : number(row, "first_release_date");
        }
        out.games.push_back(std::move(info));
    }
    return out;
}

namespace {

// Adres pliku grafiki; „” = brak. Numer z odpowiedzi trafia do adresu: tylko znaki, których IGDB używa.
std::string image_url(const json::value* art, std::string_view size) {
    const auto* o = art == nullptr ? nullptr : art->if_object();
    const std::string image = o == nullptr ? "" : text(*o, "image_id");
    const bool safe = !image.empty() && image.size() <= 64 && std::ranges::all_of(image, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
    return safe ? concat({"https://", kIgdbImageHost, "/igdb/image/upload/", size, "/", image, ".jpg"}) : "";
}

}  // namespace

std::expected<std::map<std::string, IgdbExtras>, ArtFail> igdb_extras(const IgdbQuery& query,
                                                                      const std::vector<std::string>& slugs) {
    std::map<std::string, IgdbExtras> out;
    std::set<std::string> ask;
    for (const std::string& slug : slugs) {
        if (!slug.empty() && std::ranges::all_of(slug, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            })) {
            ask.insert(slug);
        }
    }
    if (ask.empty()) {
        return out;
    }
    std::string list;
    for (const std::string& slug : ask) {
        list += concat({list.empty() ? "\"" : ",\"", slug, "\""});
    }
    const auto rows = query(
        "games", concat({"fields slug,summary,storyline,cover.image_id,artworks.image_id; where slug = (",
                         list, "); limit 500;"}));
    if (!rows) {
        return std::unexpected(rows.error());
    }
    for (const json::value& r : *rows) {
        if (const auto* o = r.if_object()) {
            std::string summary = text(*o, "summary");
            const std::string story = text(*o, "storyline");
            if (!story.empty() && !summary.contains(story)) {
                summary += (summary.empty() ? "" : "\n\n") + story;
            }
            const json::value* cover = o->if_contains("cover");
            const json::value* arts = o->if_contains("artworks");
            const json::array* pictures = arts == nullptr ? nullptr : arts->if_array();
            IgdbExtras extra{
                std::move(summary), image_url(cover, "t_cover_big_2x"),
                image_url(pictures == nullptr || pictures->empty() ? nullptr : &pictures->front(),
                          "t_1080p")};
            if (!extra.text.empty() || !extra.cover.empty() || !extra.hero.empty()) {
                out.emplace(text(*o, "slug"), std::move(extra));
            }
        }
    }
    return out;
}

}  // namespace es::catalog
