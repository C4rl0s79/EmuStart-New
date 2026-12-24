#include "es/cli/app/thegamesdb_art.hpp"

#include "es/common/url.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace es::cli::app {

namespace json = boost::json;

namespace {

constexpr int kPc = 1;

// Numery z EmustartNXT. Bez dem WHDLoad: tytuł dema bywa taki sam jak tytuł gry na Amigę.
constexpr auto kPlatforms = std::to_array<std::pair<std::string_view, int>>({
    {"3do", 25},          {"amiga", 4911},   {"amigawhdgames", 4911},
    {"atari2600", 22},    {"atari5200", 26}, {"atari7800", 27},
    {"atarijaguar", 28},  {"c64", 40},       {"dreamcast", 16},
    {"fbneo", 23},        {"fds", 7},        {"gamecube", 2},
    {"gamegear", 20},     {"gb", 4},         {"gba", 5},
    {"gbc", 41},          {"lynx", 4924},    {"mame", 23},
    {"mastersystem", 35}, {"megadrive", 18}, {"msx", 4929},
    {"n64", 3},           {"n64dd", 3},      {"nds", 8},
    {"nes", 7},           {"ngp", 4922},     {"ngpc", 4922},
    {"pcengine", 34},     {"ps2", 11},       {"ps3", 12},
    {"psp", 13},          {"psvita", 39},    {"psx", 10},
    {"satellaview", 6},   {"saturn", 17},    {"sega32x", 33},
    {"segacd", 21},       {"snes", 6},       {"snesmsu1", 6},
    {"sufami", 6},        {"wii", 9},        {"wswan", 4925},
    {"wswanc", 4925},     {"xbox360", 15},
});

std::int64_t number(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_int64() ? v->get_int64() : 0;
}

std::string text(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string();
}

const json::object& child(const json::object& o, std::string_view field) {
    static const json::object kNone;
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_object() ? v->get_object() : kNone;
}

const json::array& list(const json::object& o, std::string_view field) {
    static const json::array kNone;
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_array() ? v->get_array() : kNone;
}

class Client {
public:
    Client(const storage::SecretValue& key, ArtSend send, int reserve)
        : key_(common::url_encode(key.reveal())), send_(std::move(send)), reserve_(reserve) {}

    // `path` z `?` i parametrami, bez klucza.
    std::expected<json::object, ArtFail> get(const std::string& path) {
        const std::scoped_lock lock(mutex_);
        if (reserve_ > 0 && !left_) {
            if (auto r = ask("v1/API/Limit?"); !r) {
                return r;
            }
        }
        if (reserve_ > 0 && left_.value_or(0) <= reserve_) {
            return std::unexpected(ArtFail{});
        }
        if (left_) {
            --*left_;  // odpowiedź poda dokładny stan, o ile go zawiera
        }
        return ask(path);
    }

    // Wszystkie grafiki gry naraz: trzy rodzaje to jedno zapytanie.
    std::expected<json::array, ArtFail> images(const std::string& id) {
        {
            const std::scoped_lock lock(mutex_);
            if (const auto known = images_.find(id); known != images_.end()) {
                return known->second;
            }
        }
        const auto body =
            get("v1/Games/Images?games_id=" + id + "&filter%5Btype%5D=boxart%2Cfanart%2Cclearlogo&");
        if (!body) {
            return std::unexpected(body.error());
        }
        const std::scoped_lock lock(mutex_);
        if (images_.size() >= 64) {
            images_.clear();  // gry szukane naraz mieszczą się z zapasem
        }
        return images_[id] = list(child(child(*body, "data"), "images"), id);
    }

private:
    std::expected<json::object, ArtFail> ask(const std::string& path) {
        net::PublicRequest request;
        request.url = std::string(kTgdbApi) + path + "apikey=" + key_;
        const auto res = send_(request);
        // 403 to zły klucz albo wyczerpana pula; klucz był sprawdzony przy zapisie, więc bez komunikatu o
        // nim.
        if (res && res->result_int() == 403) {
            return std::unexpected(ArtFail{});
        }
        if (auto f = art_failure(res)) {
            return std::unexpected(*f);
        }
        if (res->result_int() == 404) {
            return json::object{};
        }
        boost::system::error_code ec;
        auto body = json::parse(res->body(), ec);
        if (ec || !body.is_object()) {
            return std::unexpected(ArtFail{});
        }
        json::object out = std::move(body.get_object());
        if (out.contains("remaining_monthly_allowance")) {
            constexpr std::int64_t kMax = 1'000'000'000;
            left_ = std::clamp<std::int64_t>(number(out, "remaining_monthly_allowance"), 0, kMax) +
                    std::clamp<std::int64_t>(number(out, "extra_allowance"), 0, kMax);
        }
        return out;
    }

    std::string key_;
    ArtSend send_;
    int reserve_;
    std::mutex mutex_;
    std::optional<std::int64_t> left_;  // brak = jeszcze nie wiadomo
    std::map<std::string, json::array> images_;
};

int platform_of(const ArtGame& game) {
    if (game.system.empty()) {
        return kPc;
    }
    const auto it = std::ranges::find(kPlatforms, game.system, &std::pair<std::string_view, int>::first);
    return it == kPlatforms.end() ? 0 : it->second;
}

std::pair<int, int> size_of(const std::string& s) {
    int w = 0;
    int h = 0;
    const char* end = s.data() + s.size();
    const auto first = std::from_chars(s.data(), end, w);
    if (first.ec != std::errc() || first.ptr == end || *first.ptr != 'x' ||
        std::from_chars(first.ptr + 1, end, h).ec != std::errc() || w <= 0 || h <= 0 || w > 16384 ||
        h > 16384) {
        return {0, 0};
    }
    return {w, h};
}

}  // namespace

ArtProviderClient thegamesdb_art(const storage::SecretValue& key, const ArtSend& send, int reserve) {
    const auto client = std::make_shared<Client>(key, send, reserve);
    ArtProviderClient out;
    out.provider = api::ArtProvider::thegamesdb;
    const auto search = [client](const ArtGame& game) -> std::expected<std::vector<ArtCandidate>, ArtFail> {
        std::string term = game.title;
        if (const auto tag = term.find_first_of("(["); tag != std::string::npos && tag > 0) {
            term.resize(tag);
        }
        const int platform = platform_of(game);
        const auto body = client->get(
            "v1.1/Games/ByGameName?name=" + common::url_encode(term) + "&" +
            (platform > 0 ? "filter%5Bplatform%5D=" + std::to_string(platform) + "&" : std::string()));
        if (!body) {
            return std::unexpected(body.error());
        }
        std::vector<ArtCandidate> found;
        for (const json::value& v : list(child(*body, "data"), "games")) {
            const auto* o = v.if_object();
            if (o == nullptr || number(*o, "id") <= 0 || text(*o, "game_title").empty()) {
                continue;
            }
            const std::string date = text(*o, "release_date");  // „1991-06-23”
            int year = 0;
            std::from_chars(date.data(), date.data() + std::min<std::size_t>(4, date.size()), year);
            found.push_back({std::to_string(number(*o, "id")), text(*o, "game_title"),
                             year >= 1950 && year <= 2100 ? std::optional(year) : std::nullopt});
        }
        return found;
    };
    out.search = search;
    out.identify = [search](const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        if (platform_of(game) == 0) {
            return std::nullopt;
        }
        const auto found = search(game);
        if (!found) {
            return std::unexpected(found.error());
        }
        return pick_game(game, *found);
    };
    out.art = [client](const std::string& id, const ArtAsk& ask) -> std::expected<ArtPage, ArtFail> {
        ArtPage page;
        const std::string_view type = ask.kind == api::MediaKind::cover  ? "boxart"
                                      : ask.kind == api::MediaKind::hero ? "fanart"
                                      : ask.kind == api::MediaKind::logo ? "clearlogo"
                                                                         : "";
        if (type.empty() || ask.animated || ask.page > 0 || id.empty() ||
            !std::ranges::all_of(id, [](char c) { return c >= '0' && c <= '9'; })) {
            return page;
        }
        const auto images = client->images(id);
        if (!images) {
            return std::unexpected(images.error());
        }
        for (const json::value& v : *images) {
            const auto* o = v.if_object();
            if (o == nullptr || text(*o, "type") != type || text(*o, "side") == "back" ||
                text(*o, "filename").empty()) {
                continue;
            }
            const std::string name = text(*o, "filename");
            const auto [w, h] = size_of(text(*o, "resolution"));
            page.items.push_back({"original/" + name, "thumb/" + name, w, h, ""});
        }
        return page;
    };
    return out;
}

}  // namespace es::cli::app
