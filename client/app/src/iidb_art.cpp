#include "es/cli/app/iidb_art.hpp"

#include "es/common/url.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <utility>

namespace es::cli::app {

namespace json = boost::json;

namespace {

std::expected<json::object, ArtFail> get(const storage::SecretValue& key, const ArtSend& send,
                                         const std::string& path) {
    net::PublicRequest request;
    request.url = std::string(kIidbApi) + path;
    request.headers = {{"X-API-Key", std::string(key.reveal())}};
    const auto res = send(request);
    if (res && res->result_int() == 403) {
        return std::unexpected(ArtFail{});  // według dokumentacji: niedozwolona operacja; zły klucz to 401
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
    return std::move(body.get_object());
}

std::string text(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string();
}

std::int64_t number(const json::object& o, std::string_view field) {
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_int64() ? v->get_int64() : 0;
}

const json::array& list(const json::object& o, std::string_view field) {
    static const json::array kNone;
    const auto* v = o.if_contains(field);
    return v != nullptr && v->is_array() ? v->get_array() : kNone;
}

std::string file_ref(const json::object& o, std::string_view field) {
    const std::string url = text(o, field);
    return url.starts_with(kIidbFiles) ? url.substr(kIidbFiles.size()) : std::string();
}

// „600x900”; inny zapis = rozmiar nieznany.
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

// Dalsze strony serwis wskazuje znacznikiem z poprzedniej odpowiedzi.
struct Cursors {
    std::mutex mutex;
    std::map<std::string, std::string> next;  // „<lista>|<strona>” → znacznik tej strony
};

}  // namespace

ArtProviderClient iidb_art(const storage::SecretValue& key, const ArtSend& send) {
    ArtProviderClient out;
    out.provider = api::ArtProvider::iidb;
    out.animated = true;
    out.extra = true;
    out.interval = std::chrono::seconds(1);  // serwis przyjmuje ok. 60 zapytań na minutę
    out.search = [key, send](const ArtGame& game) -> std::expected<std::vector<ArtCandidate>, ArtFail> {
        std::string term = game.title;
        if (const auto tag = term.find_first_of("(["); tag != std::string::npos && tag > 0) {
            term.resize(tag);  // „(USA)” psuje wyszukiwanie; porównanie i tak pomija tagi
        }
        const auto body =
            get(key, send,
                "search/parents?q=" + common::url_encode(term) + "&limit=25");  // sql-lint-allow: adres WWW
        if (!body) {
            return std::unexpected(body.error());
        }
        std::vector<ArtCandidate> found;
        for (const json::value& v : list(*body, "results")) {
            const auto* o = v.if_object();
            if (o == nullptr || number(*o, "parent_id") <= 0 || text(*o, "name").empty()) {
                continue;
            }
            const auto year = number(*o, "initial_release_year");
            found.push_back(
                {std::to_string(number(*o, "parent_id")), text(*o, "name"),
                 year >= 1950 && year <= 2100 ? std::optional(static_cast<int>(year)) : std::nullopt});
        }
        return found;
    };
    out.identify =
        [search = out.search](const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        const auto found = search(game);
        if (!found) {
            return std::unexpected(found.error());
        }
        return pick_game(game, *found);
    };
    out.art = [key, send, cursors = std::make_shared<Cursors>()](
                  const std::string& id, const ArtAsk& ask) -> std::expected<ArtPage, ArtFail> {
        ArtPage page;
        const std::string_view type = ask.kind == api::MediaKind::cover  ? "boxart"
                                      : ask.kind == api::MediaKind::hero ? "hero"
                                      : ask.kind == api::MediaKind::logo ? "logo"
                                                                         : "";
        if (type.empty() || id.empty() ||
            !std::ranges::all_of(id, [](char c) { return c >= '0' && c <= '9'; })) {
            return page;
        }
        const std::string query = "assets/parents/" + id + "/gallery?asset_type=" + std::string(type) +
                                  (ask.animated ? "&animated=true" : "&animated=false") +
                                  "&limit=50";  // sql-lint-allow: adres WWW
        const auto spot = [&](int n) { return query + "|" + std::to_string(n); };
        std::string cursor;
        if (ask.page > 0) {
            const std::scoped_lock lock(cursors->mutex);
            const auto it = cursors->next.find(spot(ask.page));
            if (it == cursors->next.end()) {
                return page;
            }
            cursor = "&cursor=" + common::url_encode(it->second);
        }
        const auto body = get(key, send, query + cursor);
        if (!body) {
            return std::unexpected(body.error());
        }
        const auto* info = body->if_contains("page");
        if (const std::string next =
                info != nullptr && info->is_object() ? text(info->get_object(), "next_cursor") : "";
            !next.empty() && next.size() <= 512) {
            const std::scoped_lock lock(cursors->mutex);
            cursors->next[spot(ask.page + 1)] = next;
            page.more = true;
        }
        for (const json::value& v : list(*body, "items")) {
            const auto* o = v.if_object();
            if (o == nullptr) {
                continue;
            }
            const std::string mime = text(*o, "mime_type");
            constexpr std::array<std::string_view, 6> kReadable{"",           "image/png", "image/jpeg",
                                                                "image/webp", "image/gif", "image/apng"};
            ArtItem item;
            item.ref = file_ref(*o, "url");
            if (item.ref.empty() || !std::ranges::contains(kReadable, mime)) {
                continue;
            }
            item.thumb = file_ref(*o, "thumbnail_url");
            std::tie(item.w, item.h) = size_of(text(*o, "resolution"));
            item.author = text(*o, "display_name");
            page.items.push_back(std::move(item));
        }
        return page;
    };
    return out;
}

}  // namespace es::cli::app
