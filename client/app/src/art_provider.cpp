#include "es/cli/app/art_provider.hpp"

#include "es/cli/app/igdb.hpp"
#include "es/cli/app/iidb_art.hpp"
#include "es/cli/app/libretro_art.hpp"
#include "es/cli/app/thegamesdb_art.hpp"
#include "es/common/url.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <utility>

namespace es::cli::app {

namespace {

namespace json = boost::json;

constexpr std::string_view kSgdbApi = "https://www.steamgriddb.com/api/v2/";
constexpr std::string_view kSgdbFiles = "https://cdn2.steamgriddb.com/";
constexpr std::string_view kIgdbFiles = "https://images.igdb.com/igdb/image/upload/";

struct SgdbData {
    json::array items;
    std::int64_t total = 0;  // wszystkie strony razem; 0 = serwis nie podał
};

// `data` z koperty odpowiedzi; 404 = pusta lista.
std::expected<SgdbData, ArtFail> sgdb_get(const storage::SecretValue& key, const ArtSend& send,
                                          const std::string& path) {
    net::PublicRequest request;
    request.url = std::string(kSgdbApi) + path;
    request.headers = {{"Authorization", "Bearer " + std::string(key.reveal())}};
    const auto res = send(request);
    if (auto f = art_failure(res)) {
        return std::unexpected(*f);
    }
    if (res->result_int() == 404) {
        return SgdbData{};
    }
    boost::system::error_code ec;
    auto body = json::parse(res->body(), ec);
    auto* root = ec ? nullptr : body.if_object();
    auto* data = root == nullptr ? nullptr : root->if_contains("data");
    if (data != nullptr && data->is_object()) {
        return SgdbData{{std::move(*data)}, 0};
    }
    if (data == nullptr || !data->is_array()) {
        return std::unexpected(ArtFail{});
    }
    const auto* total = root->if_contains("total");
    return SgdbData{std::move(data->get_array()),
                    total != nullptr && total->is_int64() ? total->get_int64() : 0};
}

std::string sgdb_ref(const json::object& o, std::string_view field) {
    const auto* url = o.if_contains(field);
    if (url == nullptr || !url->is_string()) {
        return {};
    }
    const std::string_view u = url->get_string();
    return u.starts_with(kSgdbFiles) ? std::string(u.substr(kSgdbFiles.size())) : std::string();
}

std::optional<int> year_of(const json::object& o) {
    const auto* v = o.if_contains("release_date");  // sekundy UTC, bywa null albo ujemne
    if (v == nullptr || !v->is_int64() || std::abs(v->get_int64() / 86400) > 60'000) {  // ±164 lata
        return std::nullopt;
    }
    const std::chrono::sys_seconds t{std::chrono::seconds(v->get_int64())};
    const int year =
        static_cast<int>(std::chrono::year_month_day(std::chrono::floor<std::chrono::days>(t)).year());
    return year >= 1950 && year <= 2100 ? std::optional(year) : std::nullopt;
}

std::vector<ArtCandidate> sgdb_games(const json::array& data) {
    std::vector<ArtCandidate> found;
    for (const json::value& v : data) {
        const auto* o = v.if_object();
        const auto* id = o == nullptr ? nullptr : o->if_contains("id");
        const auto* name = o == nullptr ? nullptr : o->if_contains("name");
        if (id != nullptr && id->is_int64() && name != nullptr && name->is_string()) {
            found.push_back({std::to_string(id->get_int64()), std::string(name->get_string()), year_of(*o)});
        }
    }
    return found;
}

}  // namespace

std::optional<ArtFail> art_failure(const net::NetResult<net::Response>& res) {
    if (!res) {
        return ArtFail{};
    }
    const unsigned status = res->result_int();
    if (status == 401 || status == 403) {
        return ArtFail{ArtFail::Why::rejected, {}};
    }
    if (status == 429) {
        const std::string_view after = res->base()[boost::beast::http::field::retry_after];
        int seconds = 60;
        std::from_chars(after.data(), after.data() + after.size(), seconds);
        return ArtFail{ArtFail::Why::limited, std::chrono::seconds(std::clamp(seconds, 1, 3600))};
    }
    return status == 200 || status == 404 ? std::nullopt : std::optional(ArtFail{});
}

// Kod języka ISO 639-1; nieznany traktowany jak łaciński.
static bool latin_script(std::string_view language) {
    static constexpr std::array<std::string_view, 20> kOther = {"am", "ar", "be", "bg", "el", "fa", "he",
                                                                "hi", "hy", "ja", "ka", "ko", "mk", "mn",
                                                                "ru", "sr", "th", "uk", "ur", "zh"};
    return !std::ranges::contains(kOther, language.substr(0, language.find_first_of("-_")));
}

ArtProviderClient steamgriddb(const storage::SecretValue& key, const ArtSend& send) {
    ArtProviderClient out;
    out.provider = api::ArtProvider::steamgriddb;
    out.animated = true;
    out.search = [key, send](const ArtGame& game) -> std::expected<std::vector<ArtCandidate>, ArtFail> {
        std::string term = game.title;
        if (const auto tag = term.find_first_of("(["); tag != std::string::npos && tag > 0) {
            term.resize(tag);  // „(USA)” psuje wyszukiwanie; porównanie i tak pomija tagi
        }
        auto data = sgdb_get(key, send, "search/autocomplete/" + common::url_encode(term));
        if (!data) {
            return std::unexpected(data.error());
        }
        return sgdb_games(data->items);
    };
    out.identify = [key, send, search = out.search](
                       const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        if (game.steam_app.empty()) {
            const auto found = search(game);
            if (!found) {
                return std::unexpected(found.error());
            }
            return pick_game(game, *found);
        }
        auto data = sgdb_get(key, send, "games/steam/" + common::url_encode(game.steam_app));
        if (!data) {
            return std::unexpected(data.error());
        }
        const auto found = sgdb_games(data->items);
        return found.empty() ? std::nullopt : std::optional(found.front().id);
    };
    out.art = [key, send](const std::string& id, const ArtAsk& ask) -> std::expected<ArtPage, ArtFail> {
        constexpr int kLimit = 50;  // bez `limit` serwis zwraca tylko kilka teł i logo
        constexpr std::string_view kFilters = "&nsfw=false&humor=false&limit=50&page=";
        const std::string path = ask.kind == api::MediaKind::cover
                                     ? "grids/game/" + id + "?dimensions=600x900,342x482,660x930&"
                                 : ask.kind == api::MediaKind::hero ? "heroes/game/" + id + "?"
                                                                    : "logos/game/" + id + "?";
        const std::string query =
            path + (ask.animated ? "types=animated" : "types=static") + std::string(kFilters);
        auto data = sgdb_get(key, send, query + std::to_string(ask.page));
        if (!data) {
            return std::unexpected(data.error());
        }
        ArtPage out_page;
        out_page.more = data->total > 0 ? data->total > std::int64_t{ask.page + 1} * kLimit
                                        : data->items.size() >= kLimit;
        for (const json::value& v : data->items) {
            const auto* o = v.if_object();
            ArtItem item;
            if (o != nullptr) {
                item.ref = sgdb_ref(*o, "url");
            }
            if (item.ref.empty()) {
                continue;
            }
            const auto number = [&](std::string_view field) {
                const auto* n = o->if_contains(field);
                return n != nullptr && n->is_int64() && n->get_int64() > 0 && n->get_int64() <= 16384
                           ? static_cast<int>(n->get_int64())
                           : 0;
            };
            item.w = number("width");
            item.h = number("height");
            item.thumb = sgdb_ref(*o, "thumb");
            if (item.thumb.ends_with(".webm")) {
                item.thumb.clear();  // miniatura animacji to film, którego `es-imgdec` nie czyta
            }
            const auto* language = o->if_contains("language");
            item.latin = language == nullptr || !language->is_string() ||
                         latin_script(std::string_view(language->get_string()));
            const auto* author = o->if_contains("author");
            const auto* name =
                author != nullptr && author->is_object() ? author->get_object().if_contains("name") : nullptr;
            if (name != nullptr && name->is_string()) {
                item.author = std::string(name->get_string());
            }
            out_page.items.push_back(std::move(item));
        }
        return out_page;
    };
    return out;
}

std::vector<ArtProviderClient> art_providers(const storage::SecretStore* keys, const ArtSend& send,
                                             const std::filesystem::path& lists, int tgdb_reserve) {
    std::vector<ArtProviderClient> out;
    if (const auto key =
            keys == nullptr ? std::nullopt : keys->get(art_key_name(api::ArtProvider::steamgriddb))) {
        out.push_back(steamgriddb(*key, send));
    }
    if (const auto key = keys == nullptr ? std::nullopt : keys->get(art_key_name(api::ArtProvider::iidb))) {
        out.push_back(iidb_art(*key, send));
    }
    if (const auto key = keys == nullptr ? std::nullopt : keys->get(art_key_name(api::ArtProvider::igdb))) {
        out.push_back(igdb_art(igdb(*key, send)));
    }
    out.push_back(libretro_art(send, lists));
    if (const auto key =
            keys == nullptr ? std::nullopt : keys->get(art_key_name(api::ArtProvider::thegamesdb))) {
        out.push_back(thegamesdb_art(*key, send, tgdb_reserve));
    }
    return out;
}

std::string_view art_label(api::ArtProvider provider) {
    const auto known = std::ranges::find(art_sources(), provider, &ArtSource::provider);
    return known == art_sources().end() ? "Libretro" : known->label;  // jedyny dostawca bez klucza
}

ArtGame art_game(std::string_view game_id, std::string title, std::optional<int> year) {
    ArtGame game{std::move(title), year, {}, {}};
    if (game_id.starts_with("steam:")) {
        game.steam_app = game_id.substr(6);
    } else if (game_id.starts_with("emu:")) {
        const auto rest = game_id.substr(4);
        game.system = rest.substr(0, rest.find(':'));
    } else if (game_id.starts_with("gog:")) {
        game.reissue_year = true;
    }
    return game;
}

std::optional<std::string> art_url(api::ArtProvider provider, std::string_view ref) {
    if (provider == api::ArtProvider::libretro) {
        auto url = libretro_url(ref);
        return url.empty() ? std::nullopt : std::optional(std::move(url));
    }
    const std::string_view files = provider == api::ArtProvider::steamgriddb  ? kSgdbFiles
                                   : provider == api::ArtProvider::igdb       ? kIgdbFiles
                                   : provider == api::ArtProvider::iidb       ? kIidbFiles
                                   : provider == api::ArtProvider::thegamesdb ? kTgdbFiles
                                                                              : std::string_view();
    if (files.empty() || !api::valid_art_ref(ref) || !std::ranges::all_of(ref, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                   c == '.' || c == '-' || c == '_';
        })) {
        return std::nullopt;
    }
    return std::string(files) + std::string(ref);
}

std::vector<std::string> art_file_hosts() {
    return {"cdn2.steamgriddb.com", "assets.iisu.network", "cdn.thegamesdb.net", "images.igdb.com",
            "raw.githubusercontent.com"};
}

}  // namespace es::cli::app
