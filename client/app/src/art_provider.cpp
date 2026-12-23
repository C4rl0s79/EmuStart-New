#include "es/cli/app/art_provider.hpp"

#include "es/common/url.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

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

// Małe litery bez akcentów, UTF-16.
std::wstring folded(std::string_view s) {
    if (s.empty() || s.size() > 4096) {
        return {};
    }
    std::wstring in(s.size(), L'\0');
    in.resize(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                                           in.data(), static_cast<int>(in.size()))));
    std::wstring out(in.size() * 4, L'\0');
    out.resize(static_cast<std::size_t>(FoldStringW(MAP_COMPOSITE | MAP_FOLDDIGITS, in.data(),
                                                    static_cast<int>(in.size()), out.data(),
                                                    static_cast<int>(out.size()))));
    CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    std::erase_if(out, [](wchar_t c) { return c >= 0x0300 && c <= 0x036F; });
    return out;
}

bool is_word(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || (c >= 0x80 && IsCharAlphaNumericW(c));
}

void strip_tags(std::wstring& s) {
    for (std::size_t open = s.find_first_of(L"(["); open != std::wstring::npos;
         open = s.find_first_of(L"([", open)) {
        const std::size_t close = s.find(s[open] == L'(' ? L')' : L']', open);
        if (close == std::wstring::npos) {
            return;
        }
        s.erase(open, close - open + 1);
    }
}

// „zelda, the - x” → „the zelda - x”.
void move_article(std::wstring& s) {
    static constexpr std::array<std::wstring_view, 11> kArticles{
        L"the", L"a", L"an", L"die", L"der", L"das", L"le", L"la", L"les", L"el", L"il"};
    for (std::size_t comma = s.find(L", "); comma != std::wstring::npos; comma = s.find(L", ", comma + 1)) {
        std::size_t end = comma + 2;
        while (end < s.size() && is_word(s[end])) {
            ++end;
        }
        const std::wstring word = s.substr(comma + 2, end - comma - 2);
        const std::wstring_view rest = std::wstring_view(s).substr(end);
        if (std::ranges::find(kArticles, word) != kArticles.end() &&
            (rest.empty() || rest.starts_with(L':') || rest.starts_with(L" -") || rest.starts_with(L' '))) {
            const std::wstring tail(rest);
            s.resize(comma);
            s.insert(0, word + L" ");
            s += tail;
            return;
        }
    }
}

std::wstring_view roman(std::wstring_view word) {
    static constexpr std::array<std::pair<std::wstring_view, std::wstring_view>, 15> kRoman{
        {{L"ii", L"2"},
         {L"iii", L"3"},
         {L"iv", L"4"},
         {L"v", L"5"},
         {L"vi", L"6"},
         {L"vii", L"7"},
         {L"viii", L"8"},
         {L"ix", L"9"},
         {L"xi", L"11"},
         {L"xii", L"12"},
         {L"xiii", L"13"},
         {L"xiv", L"14"},
         {L"xv", L"15"},
         {L"xvi", L"16"},
         {L"and", L""}}};  // „&” i „and” znikają jednakowo; pojedyncze „x” i „i” to częściej litery
    const auto it = std::ranges::find(kRoman, word, &std::pair<std::wstring_view, std::wstring_view>::first);
    return it == kRoman.end() ? word : it->second;
}

std::optional<ArtFail> failure(const net::NetResult<net::Response>& res) {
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

// `data` z koperty odpowiedzi; 404 = pusta lista.
std::expected<json::array, ArtFail> sgdb_get(const storage::SecretValue& key, const ArtSend& send,
                                             const std::string& path) {
    net::PublicRequest request;
    request.url = std::string(kSgdbApi) + path;
    request.headers = {{"Authorization", "Bearer " + std::string(key.reveal())}};
    const auto res = send(request);
    if (auto f = failure(res)) {
        return std::unexpected(*f);
    }
    if (res->result_int() == 404) {
        return json::array{};
    }
    boost::system::error_code ec;
    auto body = json::parse(res->body(), ec);
    auto* root = ec ? nullptr : body.if_object();
    auto* data = root == nullptr ? nullptr : root->if_contains("data");
    if (data != nullptr && data->is_object()) {
        return json::array{std::move(*data)};
    }
    if (data == nullptr || !data->is_array()) {
        return std::unexpected(ArtFail{});
    }
    return std::move(data->get_array());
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

}  // namespace

std::string title_key(std::string_view title) {
    std::wstring s = folded(title);
    strip_tags(s);
    while (!s.empty() && s.back() == L' ') {
        s.pop_back();
    }
    move_article(s);
    std::wstring out;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == L'\'' || s[i] == 0x2019) {  // „Baldur's” to jedno słowo
            ++i;
            continue;
        }
        if (!is_word(s[i])) {
            ++i;
            continue;
        }
        std::wstring word;
        for (; i < s.size() && (is_word(s[i]) || s[i] == L'\'' || s[i] == 0x2019); ++i) {
            if (is_word(s[i])) {
                word += s[i];
            }
        }
        out += roman(word);
    }
    std::string utf8(out.size() * 3, '\0');
    utf8.resize(static_cast<std::size_t>(
        WideCharToMultiByte(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), utf8.data(),
                            static_cast<int>(utf8.size()), nullptr, nullptr)));
    return utf8;
}

std::optional<std::string> pick_game(const ArtGame& game, const std::vector<ArtCandidate>& found) {
    const std::string key = title_key(game.title);
    if (key.empty()) {
        return std::nullopt;
    }
    std::vector<const ArtCandidate*> same;
    for (const ArtCandidate& c : found) {
        if (title_key(c.title) == key && (!game.year || !c.year || std::abs(*game.year - *c.year) <= 2)) {
            same.push_back(&c);
        }
    }
    if (same.size() > 1 && game.year) {
        std::erase_if(same, [](const ArtCandidate* c) { return !c->year; });
    }
    return same.size() == 1 ? std::optional(same.front()->id) : std::nullopt;
}

ArtProviderClient steamgriddb(const storage::SecretValue& key, const ArtSend& send) {
    ArtProviderClient out;
    out.provider = api::ArtProvider::steamgriddb;
    out.identify = [key, send](const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        std::string term = game.title;
        if (const auto tag = term.find_first_of("(["); tag != std::string::npos && tag > 0) {
            term.resize(tag);  // „(USA)” psuje wyszukiwanie; porównanie i tak pomija tagi
        }
        const bool by_app = !game.steam_app.empty();
        auto data = sgdb_get(key, send,
                             by_app ? "games/steam/" + common::url_encode(game.steam_app)
                                    : "search/autocomplete/" + common::url_encode(term));
        if (!data) {
            return std::unexpected(data.error());
        }
        std::vector<ArtCandidate> found;
        for (const json::value& v : *data) {
            const auto* o = v.if_object();
            const auto* id = o == nullptr ? nullptr : o->if_contains("id");
            const auto* name = o == nullptr ? nullptr : o->if_contains("name");
            if (id != nullptr && id->is_int64() && name != nullptr && name->is_string()) {
                found.push_back(
                    {std::to_string(id->get_int64()), std::string(name->get_string()), year_of(*o)});
            }
        }
        if (by_app) {
            return found.empty() ? std::nullopt : std::optional(found.front().id);
        }
        return pick_game(game, found);
    };
    out.art = [key, send](const std::string& id,
                          api::MediaKind kind) -> std::expected<std::vector<std::string>, ArtFail> {
        const std::string path = kind == api::MediaKind::cover
                                     ? "grids/game/" + id + "?dimensions=600x900,342x482,660x930&"
                                 : kind == api::MediaKind::hero ? "heroes/game/" + id + "?"
                                                                : "logos/game/" + id + "?";
        auto data = sgdb_get(key, send, path + "types=static&nsfw=false&humor=false");
        if (!data) {
            return std::unexpected(data.error());
        }
        std::vector<std::string> refs;
        for (const json::value& v : *data) {
            const auto* o = v.if_object();
            const auto* url = o == nullptr ? nullptr : o->if_contains("url");
            if (url != nullptr && url->is_string()) {
                const std::string_view u = url->get_string();
                if (u.starts_with(kSgdbFiles) && u.size() > kSgdbFiles.size()) {
                    refs.emplace_back(u.substr(kSgdbFiles.size()));
                }
            }
        }
        return refs;
    };
    return out;
}

std::optional<std::string> art_url(api::ArtProvider provider, std::string_view ref) {
    if (provider != api::ArtProvider::steamgriddb || !api::valid_art_ref(ref) ||
        !std::ranges::all_of(ref, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                   c == '.' || c == '-' || c == '_';
        })) {
        return std::nullopt;
    }
    return std::string(kSgdbFiles) + std::string(ref);
}

std::vector<std::string> art_file_hosts() {
    return {"cdn2.steamgriddb.com"};
}

}  // namespace es::cli::app
