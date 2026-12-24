#include "es/cli/app/art_provider.hpp"

#include "es/cli/app/igdb.hpp"
#include "es/cli/app/iidb_art.hpp"
#include "es/cli/app/libretro_art.hpp"
#include "es/cli/app/thegamesdb_art.hpp"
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
#include <ranges>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace json = boost::json;

constexpr std::string_view kSgdbApi = "https://www.steamgriddb.com/api/v2/";
constexpr std::string_view kSgdbFiles = "https://cdn2.steamgriddb.com/";
constexpr std::string_view kIgdbFiles = "https://images.igdb.com/igdb/image/upload/";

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

std::vector<std::string> title_names(const std::string& title) {
    std::vector<std::string> out{title};
    constexpr std::string_view kSep = " / ";
    if (title.find(kSep) != std::string::npos) {
        for (const auto part : std::views::split(std::string_view(title), kSep)) {
            if (!part.empty()) {
                out.emplace_back(part.begin(), part.end());
            }
        }
    }
    return out;
}

std::string title_start(std::string_view title) {
    for (const std::string_view cut : {" (", " [", " - ", ": "}) {
        if (const auto at = title.find(cut); at != std::string_view::npos && at > 0) {
            title = title.substr(0, at);
        }
    }
    for (;;) {
        const auto space = title.find_last_of(' ');
        if (space == std::string_view::npos || space == 0) {
            return title_key(title);
        }
        const std::string last = title_key(title.substr(space + 1));  // „II” i „'98” to też liczby
        if (!std::ranges::all_of(last, [](char c) { return c >= '0' && c <= '9'; })) {
            return title_key(title);
        }
        title = title.substr(0, space);
    }
}

namespace {

std::string trimmed(std::string_view s) {
    constexpr std::string_view kEdge = " :;,-";
    const auto from = s.find_first_not_of(kEdge);
    return from == std::string_view::npos ? std::string()
                                          : std::string(s.substr(from, s.find_last_not_of(kEdge) - from + 1));
}

std::set<std::string> title_words(std::string_view title) {
    std::set<std::string> out;
    for (std::size_t at = 0; at < title.size();) {
        const auto end = std::min(title.find_first_of(" -:/,.()[]&+", at), title.size());
        if (auto word = title_key(title.substr(at, end - at)); !word.empty()) {
            out.insert(std::move(word));
        }
        at = end + 1;
    }
    return out;
}

}  // namespace

std::vector<std::string> search_phrases(std::string_view title) {
    std::vector<std::string> out;
    const auto add = [&](std::string_view s) {
        std::string phrase = trimmed(s);
        for (const std::string_view article : {", The", ", A", ", An"}) {
            if (phrase.ends_with(article)) {
                phrase.resize(phrase.size() - article.size());
            }
        }
        if (!phrase.empty() && std::ranges::find(out, phrase) == out.end()) {
            out.push_back(std::move(phrase));
        }
    };
    if (const auto tag = title.find_first_of("(["); tag != std::string_view::npos && tag > 0) {
        title = title.substr(0, tag);
    }
    add(title);
    for (const std::string_view sep : {" / ", " - ", ": "}) {
        if (const auto at = title.find(sep); at != std::string_view::npos) {
            const std::string_view after = title.substr(at + sep.size());
            if (after.find(' ') != std::string_view::npos) {
                add(after);  // „007 - A View to a Kill”: podtytuł mówi więcej niż numer
            }
            add(title.substr(0, at));
        }
    }
    const auto first = title.find(' ');
    const auto second = first == std::string_view::npos ? first : title.find(' ', first + 1);
    if (second != std::string_view::npos) {
        add(title.substr(0, second));
    }
    if (first != std::string_view::npos && first >= 4) {
        add(title.substr(0, first));
    }
    return out;
}

void rank_games(const ArtGame& game, std::vector<ArtCandidate>& found) {
    const std::string key = title_key(game.title);
    const auto words = title_words(game.title);
    const auto score = [&](const ArtCandidate& c) {
        const auto other = title_words(c.title);
        const auto common = std::ranges::count_if(words, [&](const auto& w) { return other.contains(w); });
        const int alike =
            title_key(c.title) == key
                ? 1000
                : static_cast<int>(200 * common /
                                   std::max<std::ptrdiff_t>(1, std::ssize(words) + std::ssize(other)));
        const int years = game.year && c.year ? std::min(9, std::abs(*game.year - *c.year)) : 5;
        return (10 * alike) - years;  // rok rozstrzyga tylko między równie podobnymi
    };
    // Wynik liczony raz na kandydata: krótkie hasło w zbiorze Libretro daje ich tysiące.
    std::vector<std::pair<int, ArtCandidate>> scored;
    scored.reserve(found.size());
    for (ArtCandidate& c : found) {
        const int points = score(c);
        scored.emplace_back(points, std::move(c));
    }
    std::ranges::stable_sort(scored, std::ranges::greater{}, &std::pair<int, ArtCandidate>::first);
    std::ranges::transform(scored, found.begin(), [](auto& s) { return std::move(s.second); });
}

std::optional<std::string> pick_game(const ArtGame& game, const std::vector<ArtCandidate>& found) {
    const std::string key = title_key(game.title);
    if (key.empty()) {
        return std::nullopt;
    }
    // Serwisy mają kilka wpisów o tym samym tytule: wygrywa najbliższy rok, przy równym pierwszy na liście.
    constexpr int kSameRelease = 2;
    constexpr int kNoYear = 1000;
    const ArtCandidate* best = nullptr;
    int nearest = 0;
    bool only = true;
    for (const ArtCandidate& c : found) {
        if (title_key(c.title) != key) {
            continue;
        }
        const int years = game.year && c.year ? std::abs(*game.year - *c.year) : kNoYear;
        if (years != kNoYear && years > kSameRelease && !game.reissue_year) {
            continue;  // ten sam tytuł z innych lat to zwykle inna gra
        }
        only = best == nullptr;
        if (best == nullptr || years < nearest) {
            best = &c;
            nearest = years;
        }
    }
    // Bez roku gry nie wiadomo, który z kilku wpisów jest właściwy.
    return best != nullptr && (game.year || only) ? std::optional(best->id) : std::nullopt;
}

std::string without_edition(const std::string& title) {
    constexpr std::array<std::string_view, 14> kEditions{"game of the year edition",
                                                         "game of the year",
                                                         "goty edition",
                                                         "goty",
                                                         "director's cut",
                                                         "director’s cut",
                                                         "the final cut",
                                                         "complete pack",
                                                         "commander pack",
                                                         "classic",
                                                         "complete",
                                                         "enhanced",
                                                         "platinum",
                                                         "gold"};
    const auto lower = [](std::string s) {
        std::ranges::transform(s, s.begin(),
                               [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        return s;
    };
    std::string out = trimmed(title);
    for (bool cut = true; cut;) {
        cut = false;
        const std::string low = lower(out);
        std::size_t at = std::string::npos;
        if (low.ends_with(" edition")) {  // „Definitive Edition”, „30th Anniversary Edition”
            at = low.rfind(' ', low.size() - 9);
            if (at != std::string::npos && low.substr(at).starts_with(" anniversary")) {
                at = low.rfind(' ', at - 1);
            }
        }
        for (const std::string_view e : kEditions) {
            if (low.size() > e.size() + 1 && low.ends_with(e) && low[low.size() - e.size() - 1] == ' ') {
                at = std::min(at, low.size() - e.size() - 1);
            }
        }
        if (at != std::string::npos && at > 0) {
            std::string left = trimmed(std::string_view(out).substr(0, at));
            if (lower(left).ends_with(" the")) {
                left = trimmed(std::string_view(left).substr(0, left.size() - 4));
            }
            if (!title_key(left).empty()) {
                out = std::move(left);
                cut = true;
            }
        }
    }
    return out;
}

std::expected<std::optional<std::string>, ArtFail> identify_game(const ArtProviderClient& provider,
                                                                 const ArtGame& game) {
    auto names = title_names(game.title);
    // „Gold”, „GOTY” czy „Director's Cut” często nie mają osobnego wpisu: na końcu tytuł podstawowy.
    if (auto plain = without_edition(game.title); title_key(plain) != title_key(game.title)) {
        names.push_back(std::move(plain));
    }
    for (const std::string& name : names) {
        ArtGame named = game;
        named.title = name;
        auto id = provider.identify(named);
        if (!id || *id) {
            return id;
        }
    }
    return std::nullopt;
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
