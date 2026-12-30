#include "es/catalog/art.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include "es/common/utf8.hpp"

#include <unicode/uchar.h>
#include <unicode/unorm2.h>
#endif

#include <array>
#include <cstdlib>
#include <ranges>
#include <set>
#include <utility>

namespace es::catalog {

namespace {

#ifndef _WIN32
// Jednostki UTF-16 po jednej w `wchar_t`, jak na Windows: klucze muszą być takie same jak na serwerze.
std::wstring decomposed(std::string_view s) {
    const auto in = common::utf8_to_utf16(s);
    if (!in) {
        return {};
    }
    UErrorCode err = U_ZERO_ERROR;
    const UNormalizer2* nfd = unorm2_getNFDInstance(&err);
    std::u16string out(in->size() * 4, u'\0');
    const std::int32_t n = unorm2_normalize(nfd, in->data(), static_cast<std::int32_t>(in->size()),
                                            out.data(), static_cast<std::int32_t>(out.size()), &err);
    if (U_FAILURE(err)) {
        return {};
    }
    out.resize(static_cast<std::size_t>(n));
    std::wstring wide;
    for (const char16_t c : out) {
        const std::int32_t digit = u_charDigitValue(c);
        wide += digit >= 0 ? static_cast<wchar_t>(U'0' + static_cast<char32_t>(digit))
                           : static_cast<wchar_t>(u_tolower(c));
    }
    return wide;
}
#endif

// Małe litery bez akcentów, UTF-16.
std::wstring folded(std::string_view s) {
    if (s.empty() || s.size() > 4096) {
        return {};
    }
#ifdef _WIN32
    std::wstring in(s.size(), L'\0');
    in.resize(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                                           in.data(), static_cast<int>(in.size()))));
    std::wstring out(in.size() * 4, L'\0');
    out.resize(static_cast<std::size_t>(FoldStringW(MAP_COMPOSITE | MAP_FOLDDIGITS, in.data(),
                                                    static_cast<int>(in.size()), out.data(),
                                                    static_cast<int>(out.size()))));
    CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
#else
    std::wstring out = decomposed(s);
#endif
    std::erase_if(out, [](wchar_t c) { return c >= 0x0300 && c <= 0x036F; });
    return out;
}

#ifndef _WIN32
bool IsCharAlphaNumericW(wchar_t c) {
    return u_isalnum(static_cast<UChar32>(c)) != 0;
}
#endif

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
#ifdef _WIN32
    std::string utf8(out.size() * 3, '\0');
    utf8.resize(static_cast<std::size_t>(
        WideCharToMultiByte(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), utf8.data(),
                            static_cast<int>(utf8.size()), nullptr, nullptr)));
    return utf8;
#else
    std::u16string units;
    for (const wchar_t c : out) {
        units += static_cast<char16_t>(c);
    }
    return common::utf16_to_utf8(units).value_or(std::string());
#endif
}

std::vector<std::string> title_names(const std::string& title) {
    std::vector<std::string> out{title};
    constexpr std::string_view kSep = " / ";
    if (title.find(kSep) != std::string::npos) {
        for (const auto part : std::views::split(std::string_view(title), kSep)) {
            if (!part.empty() && out.size() <= 8) {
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

}  // namespace es::catalog
