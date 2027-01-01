#include "es/api/dto.hpp"

#include "es/api/events.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <functional>
#include <initializer_list>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace es::api {

namespace json = boost::json;

namespace {

// ------------------------------------------------------------------------------------------------ błąd
// wewnętrzny Walidacja rzuca `Reject`; publiczne parsery łapią go na granicy i zwracają `std::unexpected`.
struct Reject {
    ApiError error;
};

[[noreturn]] void reject(ErrorCode code, const std::string& pointer, std::string reason) {
    throw Reject{ApiError{code, pointer, std::move(reason)}};
}

[[noreturn]] void invalid(const std::string& pointer, std::string reason) {
    reject(ErrorCode::validation_failed, pointer, std::move(reason));
}

std::string child_pointer(const std::string& parent, std::string_view key) {
    std::string out = parent;
    out.push_back('/');
    // RFC 6901: ~ -> ~0, / -> ~1; znaki sterujące jako \u00XX (wskaźnik trafia tylko do komunikatu błędu).
    for (const char c : key) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else if (u < 0x20U || u == 0x7FU) {
            constexpr std::string_view kHex = "0123456789ABCDEF";
            out += "\\u00";
            out.push_back(kHex[u >> 4U]);
            out.push_back(kHex[u & 0x0FU]);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string index_pointer(const std::string& parent, std::size_t index) {
    return parent + "/" + std::to_string(index);
}

// ------------------------------------------------------------------------------------------------ walidatory
// napisów
constexpr bool is_hex_lower(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}
constexpr bool is_base64url(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
constexpr bool is_alnum(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool all_of_chars(std::string_view s, bool (*pred)(char) noexcept) noexcept {
    return std::ranges::all_of(s, [pred](char c) { return pred(c); });
}

// Liczba punktów kodowych w poprawnym UTF-8 (JSON z Boost.JSON jest już zwalidowany).
std::size_t code_points(std::string_view s) noexcept {
    std::size_t n = 0;
    for (const char c : s) {
        if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            ++n;
        }
    }
    return n;
}

// Punkt kodowy zabroniony w tekście wyświetlanym (DeviceName, DisplayText): sterujące C0, DEL i C1,
// separatory wiersza i akapitu, znaki sterujące kierunkiem (bidi) i znaki zerowej szerokości. Takimi znakami
// da się ukryć albo odwrócić fragment nazwy w oknie zatwierdzania urządzenia.
// Do tego znaki formatujące i niewidoczne, którymi da się ukryć tekst: miękki dywiz, łącznik grafemów,
// wypełniacze Hangul, niewidoczne samogłoski khmerskie, selektory wariantów (też mongolskie), niewidoczne
// operatory, adnotacje międzyliniowe, formatowanie muzyczne, znaki tagów i obszary prywatne.
constexpr bool in(char32_t cp, char32_t lo, char32_t hi) noexcept {
    return cp >= lo && cp <= hi;
}
constexpr bool forbidden_display_cp(char32_t cp) noexcept {
    return cp < 0x20U || in(cp, 0x7FU, 0x9FU) || cp == 0x00ADU || cp == 0x034FU || cp == 0x061CU ||
           cp == 0x115FU || cp == 0x1160U || in(cp, 0x17B4U, 0x17B5U) || in(cp, 0x180BU, 0x180FU) ||
           in(cp, 0x200BU, 0x200FU) || in(cp, 0x2028U, 0x202EU) || in(cp, 0x2060U, 0x2064U) ||
           in(cp, 0x2066U, 0x206FU) || cp == 0x3164U || in(cp, 0xE000U, 0xF8FFU) ||
           in(cp, 0xFE00U, 0xFE0FU) || cp == 0xFEFFU || cp == 0xFFA0U || in(cp, 0xFFF0U, 0xFFFBU) ||
           in(cp, 0x1D173U, 0x1D17AU) || in(cp, 0xE0000U, 0xE007FU) || in(cp, 0xE0100U, 0xE01EFU) ||
           cp >= 0xF0000U;
}

// Wejście to poprawny UTF-8 (Boost.JSON z allow_invalid_utf8 = false); ucięta sekwencja = odrzucenie.
bool no_controls(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto lead = static_cast<unsigned char>(s[i]);
        std::size_t len = 1;
        char32_t cp = lead;
        if (lead >= 0xF0U) {
            len = 4;
            cp = lead & 0x07U;
        } else if (lead >= 0xE0U) {
            len = 3;
            cp = lead & 0x0FU;
        } else if (lead >= 0xC0U) {
            len = 2;
            cp = lead & 0x1FU;
        }
        if (i + len > s.size()) {
            return false;
        }
        for (std::size_t k = 1; k < len; ++k) {
            cp = (cp << 6U) | (static_cast<unsigned char>(s[i + k]) & 0x3FU);
        }
        if (forbidden_display_cp(cp)) {
            return false;
        }
        i += len;
    }
    return true;
}

bool valid_server_id(std::string_view s) noexcept {
    return s.size() == 32 && all_of_chars(s, is_hex_lower);
}
bool valid_sha256(std::string_view s) noexcept {
    return s.size() == 64 && all_of_chars(s, is_hex_lower);
}
bool valid_login(std::string_view s) noexcept {
    return s.size() >= 3 && s.size() <= 32 && std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
           });
}
bool valid_password(std::string_view s) noexcept {
    const std::size_t n = code_points(s);
    return n >= 12 && n <= 256 && s.find('\0') == std::string_view::npos;
}
bool valid_device_name(std::string_view s) noexcept {
    const std::size_t n = code_points(s);
    return n >= 1 && n <= 64 && no_controls(s);
}
bool valid_display_text(std::string_view s) noexcept {
    return code_points(s) <= 256 && no_controls(s);
}
constexpr std::int64_t kMaxReleaseSeconds = 100'000'000'000;
bool valid_title(std::string_view s) noexcept {
    const std::size_t n = code_points(s);
    return n >= 1 && n <= 256 && no_controls(s);
}
bool valid_web_url_or_empty(std::string_view s) noexcept {
    return s.empty() || (s.starts_with("https://") && s.size() <= 512 && no_controls(s));
}
bool valid_system_id(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 32 && std::ranges::all_of(s, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}
// Tekst spanu: bez znaków sterujących poza \t i \n (wzorzec openapi `DescriptionBlocks`).
bool valid_span_text(std::string_view s) noexcept {
    const std::size_t n = code_points(s);
    return n >= 1 && n <= kMaxSpanChars && std::ranges::none_of(s, [](char c) {
               const auto u = static_cast<unsigned char>(c);
               return (u < 0x20U && u != 0x09U && u != 0x0AU) || u == 0x7FU;
           });
}
bool valid_language_tag(std::string_view s) noexcept {
    if (s.size() > 35) {
        return false;
    }
    std::size_t i = 0;
    const auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    while (i < s.size() && alpha(s[i])) {
        ++i;
    }
    if (i < 2 || i > 3) {
        return false;
    }
    int subtags = 0;
    while (i < s.size()) {
        if (s[i] != '-' || ++subtags > 3) {
            return false;
        }
        const std::size_t start = ++i;
        while (i < s.size() && is_alnum(s[i])) {
            ++i;
        }
        if (i - start < 2 || i - start > 8) {
            return false;
        }
    }
    return true;
}
bool valid_gog_product_id(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 20 &&
           std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}
bool valid_serial(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 32 && std::ranges::all_of(s, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}
bool valid_genre(std::string_view s) noexcept {
    return code_points(s) <= 64 && no_controls(s);
}
// RRRR-MM-DD z poprawnym miesiącem i dniem (z latami przestępnymi).
bool valid_date(std::string_view s) noexcept {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') {
        return false;
    }
    int v[3] = {0, 0, 0};
    const std::size_t starts[3] = {0, 5, 8};
    const std::size_t lens[3] = {4, 2, 2};
    for (int k = 0; k < 3; ++k) {
        for (std::size_t j = 0; j < lens[k]; ++j) {
            const char c = s[starts[k] + j];
            if (c < '0' || c > '9') {
                return false;
            }
            v[k] = (v[k] * 10) + (c - '0');
        }
    }
    const int y = v[0];
    const int m = v[1];
    const int d = v[2];
    if (m < 1 || m > 12 || d < 1) {
        return false;
    }
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return d <= kDays[m - 1] + ((m == 2 && leap) ? 1 : 0);
}
bool has_token_body(std::string_view s, std::string_view prefix) noexcept {
    return s.size() == prefix.size() + 43 && s.starts_with(prefix) &&
           all_of_chars(s.substr(prefix.size()), is_base64url);
}
bool valid_device_token(std::string_view s) noexcept {
    return has_token_body(s, "esd_");
}
bool valid_access_token(std::string_view s) noexcept {
    return has_token_body(s, "esa_");
}
bool valid_poll_secret(std::string_view s) noexcept {
    return s.size() == 43 && all_of_chars(s, is_base64url);
}
// Crockford base32 bez I, L, O, U (wzorzec openapi: [0-9A-HJKMNP-TV-Z]).
bool valid_enroll_code(std::string_view s) noexcept {
    return s.size() == 13 && std::ranges::all_of(s, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'H') || c == 'J' || c == 'K' || c == 'M' ||
                      c == 'N' || (c >= 'P' && c <= 'T') || (c >= 'V' && c <= 'Z');
           });
}

// ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$, ≤ 64 znaków.
bool valid_semver(std::string_view s) noexcept {
    if (s.empty() || s.size() > 64) {
        return false;
    }
    std::size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        const std::size_t start = i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            ++i;
        }
        if (i == start) {
            return false;
        }
        if (part < 2) {
            if (i >= s.size() || s[i] != '.') {
                return false;
            }
            ++i;
        }
    }
    const auto ident_char = [](char c) { return is_alnum(c) || c == '.' || c == '-'; };
    const auto optional_tail = [&](char lead) {
        if (i < s.size() && s[i] == lead) {
            ++i;
            const std::size_t start = i;
            while (i < s.size() && ident_char(s[i])) {
                ++i;
            }
            return i > start;
        }
        return true;
    };
    return optional_tail('-') && optional_tail('+') && i == s.size();
}

// ------------------------------------------------------------------------------------------------ czytnik
// obiektu Ścisły czytnik: każde pole czytane jest jednokrotnie, a `finish()` odrzuca pola, których nikt nie
// zażądał.
class Obj {
public:
    Obj(const json::value& v, std::string pointer) : pointer_(std::move(pointer)) {
        obj_ = v.if_object();
        if (obj_ == nullptr) {
            invalid(pointer_, "oczekiwano obiektu");
        }
    }

    [[nodiscard]] const std::string& pointer() const noexcept { return pointer_; }

    // Pole opcjonalne; JSON `null` równa się brakowi (anyOf [typ, null]).
    const json::value* find(std::string_view key) {
        const auto it = obj_->find(key);
        if (it == obj_->end()) {
            return nullptr;
        }
        ++used_;
        return it->value().is_null() ? nullptr : &it->value();
    }

    const json::value& require(std::string_view key) {
        const json::value* v = find(key);
        if (v == nullptr) {
            invalid(child_pointer(pointer_, key), "pole wymagane");
        }
        return *v;
    }

    // Pola, których nie zażądał żaden getter, są nieznane (additionalProperties: false).
    void finish() const {
        if (used_ == obj_->size()) {
            return;
        }
        for (const auto& kv : *obj_) {
            if (!known_.contains(std::string(kv.key()))) {
                invalid(child_pointer(pointer_, kv.key()), "nieznane pole");
            }
        }
        invalid(pointer_, "nieznane pole");
    }

    void declare(std::initializer_list<std::string_view> keys) {
        for (const auto k : keys) {
            known_.emplace(k);
        }
    }

    // Typowane gettery. `*_opt` zwraca nullopt dla braku albo null.
    std::int64_t id(std::string_view key) { return int_in(require(key), key, 1, kMaxId); }
    std::optional<std::int64_t> id_opt(std::string_view key) {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<std::int64_t>(int_in(*v, key, 1, kMaxId));
    }
    std::int64_t release_s(std::string_view key) {
        return int_in(require(key), key, -kMaxReleaseSeconds, kMaxReleaseSeconds);
    }
    std::int64_t unix_ms(std::string_view key) { return int_in(require(key), key, 0, kMaxId); }
    std::optional<std::int64_t> unix_ms_opt(std::string_view key) {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<std::int64_t>(int_in(*v, key, 0, kMaxId));
    }
    std::optional<int> small_int_opt(std::string_view key, std::int64_t lo, std::int64_t hi) {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<int>(static_cast<int>(int_in(*v, key, lo, hi)));
    }
    int small_int(std::string_view key, std::int64_t lo, std::int64_t hi) {
        return static_cast<int>(int_in(require(key), key, lo, hi));
    }

    // Wartość logiczna pola już znalezionego przez `find` (pole opcjonalne z domyślnym false).
    bool boolean_value(std::string_view key) {
        const json::value* v = obj_->if_contains(key);
        if (v == nullptr || !v->is_bool()) {
            invalid(child_pointer(pointer_, key), "oczekiwano wartości logicznej");
        }
        return v->get_bool();
    }

    bool boolean(std::string_view key) {
        const json::value& v = require(key);
        if (!v.is_bool()) {
            invalid(child_pointer(pointer_, key), "oczekiwano wartości logicznej");
        }
        return v.get_bool();
    }

    std::string str(std::string_view key, bool (*valid)(std::string_view) noexcept, const char* what) {
        return string_of(require(key), key, valid, what);
    }
    std::optional<std::string> str_opt(std::string_view key, bool (*valid)(std::string_view) noexcept,
                                       const char* what) {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<std::string>(string_of(*v, key, valid, what));
    }

    template <class E>
    E enum_of(std::string_view key) {
        return enum_value<E>(require(key), key);
    }
    template <class E>
    std::optional<E> enum_opt(std::string_view key) {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<E>(enum_value<E>(*v, key));
    }

    // Tablica z limitem długości; elementy czyta `read(element, pointer)`.
    template <class Read>
    auto array(std::string_view key, std::size_t max_items, Read&& read) {
        return array_of(require(key), key, max_items, std::forward<Read>(read));
    }
    template <class Read>
    auto array_opt(std::string_view key, std::size_t max_items, Read&& read) {
        using Elem = std::decay_t<std::invoke_result_t<Read&, const json::value&, const std::string&>>;
        std::optional<std::vector<Elem>> out;
        if (const json::value* v = find(key)) {
            out = array_of(*v, key, max_items, read);
        }
        return out;
    }

    const json::value& child(std::string_view key) { return require(key); }

    // Czy pole występuje (także z wartością `null`); `find` liczy je jako użyte.
    [[nodiscard]] bool present(std::string_view key) const { return obj_->contains(key); }
    // Pole wymagane, które może mieć wartość `null` (`required` + `anyOf [typ, null]`).
    void require_present(std::string_view key) const {
        if (!obj_->contains(key)) {
            invalid(child_pointer(pointer_, key), "pole wymagane");
        }
    }

private:
    [[nodiscard]] std::int64_t int_in(const json::value& v, std::string_view key, std::int64_t lo,
                                      std::int64_t hi) const {
        const std::string ptr = child_pointer(pointer_, key);
        if (!v.is_int64()) {
            // Liczby zmiennoprzecinkowe (także 1.0) i uint64 > INT64_MAX nie są liczbami całkowitymi
            // kontraktu.
            invalid(ptr,
                    v.is_number() ? "liczba poza zakresem lub niecałkowita" : "oczekiwano liczby całkowitej");
        }
        const std::int64_t n = v.get_int64();
        if (n < lo || n > hi) {
            invalid(ptr, "liczba poza zakresem");
        }
        return n;
    }

    [[nodiscard]] std::string string_of(const json::value& v, std::string_view key,
                                        bool (*valid)(std::string_view) noexcept, const char* what) const {
        const std::string ptr = child_pointer(pointer_, key);
        if (!v.is_string()) {
            invalid(ptr, "oczekiwano napisu");
        }
        const std::string_view s{v.get_string()};
        if (!valid(s)) {
            invalid(ptr, std::string("niepoprawna wartość: ") + what);  // bez wartości (może być sekretem)
        }
        return std::string(s);
    }

    template <class E>
    [[nodiscard]] E enum_value(const json::value& v, std::string_view key) const {
        const std::string ptr = child_pointer(pointer_, key);
        if (!v.is_string()) {
            invalid(ptr, "oczekiwano napisu");
        }
        const auto parsed = parse<E>(std::string_view{v.get_string()});
        if (!parsed) {
            invalid(ptr, "nieznana wartość wyliczenia");
        }
        return *parsed;
    }

    template <class Read>
    [[nodiscard]] auto array_of(const json::value& v, std::string_view key, std::size_t max_items,
                                Read&& read) const {
        const std::string ptr = child_pointer(pointer_, key);
        const json::array* arr = v.if_array();
        if (arr == nullptr) {
            invalid(ptr, "oczekiwano tablicy");
        }
        if (arr->size() > max_items) {
            invalid(ptr, "za dużo elementów");
        }
        std::vector<std::decay_t<std::invoke_result_t<Read&, const json::value&, const std::string&>>> out;
        out.reserve(arr->size());
        for (std::size_t i = 0; i < arr->size(); ++i) {
            out.push_back(read((*arr)[i], index_pointer(ptr, i)));
        }
        return out;
    }

    const json::object* obj_ = nullptr;
    std::string pointer_;
    std::size_t used_ = 0;
    std::unordered_set<std::string> known_;
};

// Rejestruje pola, które czytnik zna, i odrzuca nieznane. Wywołuj PO odczycie wszystkich pól.
class Scope {
public:
    Scope(const json::value& v, std::string pointer, std::initializer_list<std::string_view> keys)
        : obj_(v, std::move(pointer)) {
        obj_.declare(keys);
    }
    Obj& operator*() noexcept { return obj_; }
    Obj* operator->() noexcept { return &obj_; }
    void done() const { obj_.finish(); }

private:
    Obj obj_;
};

// ------------------------------------------------------------------------------------------------ parsowanie
// treści Wykrywa powtórzone klucze w tym samym obiekcie (Boost.JSON zachowałby ostatni). Wejście jest już
// poprawnym JSON.
bool has_duplicate_keys(std::string_view text) {
    struct Frame {
        bool is_object;
        std::unordered_set<std::string> keys;
    };
    std::vector<Frame> stack;
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '{' || c == '[') {
            stack.push_back(Frame{c == '{', {}});
            ++i;
        } else if (c == '}' || c == ']') {
            if (!stack.empty()) {
                stack.pop_back();
            }
            ++i;
        } else if (c == '"') {
            const std::size_t start = i++;
            while (i < text.size() && text[i] != '"') {
                i += (text[i] == '\\') ? 2 : 1;
            }
            const std::size_t end = std::min(i + 1, text.size());
            i = end;
            std::size_t j = end;
            while (j < text.size() &&
                   (text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) {
                ++j;
            }
            if (!stack.empty() && stack.back().is_object && j < text.size() && text[j] == ':') {
                // Klucz: dekodowanie escape'ów przez parser, żeby "a" i "a" były tym samym kluczem.
                boost::system::error_code ec;
                const json::value key = json::parse(text.substr(start, end - start), ec);
                if (ec || !key.is_string()) {
                    return false;  // niemożliwe dla zwalidowanego wejścia; poprzedni parser już zgłosił błąd
                }
                if (!stack.back().keys.emplace(std::string(key.get_string())).second) {
                    return true;
                }
            }
        } else {
            ++i;
        }
    }
    return false;
}

// `-0` poza napisami. Boost.JSON czyta je jako int64 0, więc różnicę widać tylko w tekście; wejście jest już
// poprawnym JSON-em, więc wystarczy pominąć napisy i ich escape'y.
bool has_negative_zero(std::string_view text) noexcept {
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '-' && i + 1 < text.size() && text[i + 1] == '0' &&
                   (i == 0 || (text[i - 1] != 'e' && text[i - 1] != 'E'))) {  // `1e-05` to wykładnik
            const std::size_t next = i + 2;
            const bool fraction =
                next < text.size() && (text[next] == '.' || text[next] == 'e' || text[next] == 'E');
            if (!fraction) {
                return true;
            }
        }
    }
    return false;
}

json::value parse_body(std::string_view body, std::size_t max_body) {
    if (body.size() > max_body) {
        reject(ErrorCode::limit_exceeded, "", "treść żądania przekracza limit trasy");
    }
    if (body.empty()) {
        reject(ErrorCode::bad_request, "", "pusta treść");
    }
    json::parse_options opts;
    opts.max_depth = 8;  // najgłębszy DTO tras Etapu 3 ma 4 poziomy
    opts.allow_comments = false;
    opts.allow_trailing_commas = false;
    opts.allow_invalid_utf8 = false;
    boost::system::error_code ec;
    json::value v = json::parse(body, ec, json::storage_ptr{}, opts);
    if (ec == json::error::too_deep) {
        reject(ErrorCode::limit_exceeded, "", "zbyt głęboko zagnieżdżony JSON");
    }
    if (ec) {
        reject(ErrorCode::bad_request, "", "niepoprawny JSON");
    }
    if (has_negative_zero(body)) {
        invalid("", "liczba -0 nie jest dozwolona");
    }
    if (has_duplicate_keys(body)) {
        invalid("", "powtórzony klucz");
    }
    return v;
}

// Wspólne obramowanie parsera: limit, JSON, odczyt, odrzucenie nieznanych pól; wyjątki zamieniane na błąd.
template <class T, class Read>
ParseResult<T> parse_dto(std::string_view body, std::size_t max_body, Read&& read) noexcept {
    try {
        const json::value v = parse_body(body, max_body);
        return read(v);
    } catch (const Reject& r) {
        return std::unexpected(r.error);
    } catch (const std::exception&) {
        return std::unexpected(ApiError{ErrorCode::internal, "", "błąd wewnętrzny parsera"});
    }
}

std::size_t request_limit(RouteId id) noexcept {
    return route(id).max_body;
}

// ------------------------------------------------------------------------------------------------ czytniki
// DTO
UserSelf read_user_self(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "login", "role"});
    UserSelf out;
    out.id = o->id("id");
    out.login = o->str("login", valid_login, "login");
    out.role = o->enum_of<UserRole>("role");
    o.done();
    return out;
}

Device read_device(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "name", "state", "created_at", "last_seen", "revoked_at", "current"});
    Device out;
    out.id = o->id("id");
    out.name = o->str("name", valid_device_name, "nazwa urządzenia");
    out.state = o->enum_of<DeviceState>("state");
    out.created_at = o->unix_ms("created_at");
    out.last_seen = o->unix_ms_opt("last_seen");
    out.revoked_at = o->unix_ms_opt("revoked_at");
    out.current = o->boolean("current");
    o.done();
    return out;
}

EnrollRequestInfo read_enroll_request_info(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "user_id", "login", "device_name", "created_at", "expires_at", "state"});
    EnrollRequestInfo out;
    out.id = o->id("id");
    out.user_id = o->id("user_id");
    out.login = o->str("login", valid_login, "login");
    out.device_name = o->str("device_name", valid_device_name, "nazwa urządzenia");
    out.created_at = o->unix_ms("created_at");
    out.expires_at = o->unix_ms("expires_at");
    out.state = o->enum_of<EnrollState>("state");
    o.done();
    return out;
}

ProblemError read_problem_error(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"pointer", "reason"});
    const auto any_text = +[](std::string_view s) noexcept { return code_points(s) <= 256; };
    ProblemError out;
    out.pointer = o->str("pointer", any_text, "pointer");
    out.reason = o->str("reason", any_text, "reason");
    o.done();
    return out;
}

std::vector<std::string> read_unique_strings(const json::value& v, const std::string& ptr, std::size_t max,
                                             bool (*valid)(std::string_view) noexcept);

LibraryItem read_library_item(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr,
            {"id", "source", "system_id", "title", "sort_title", "year", "cover_sha256", "flags", "genres",
             "players", "developer", "regions", "size", "rev"});
    LibraryItem out;
    out.id = o->str("id", valid_game_key, "id");
    out.source = o->enum_of<GameSource>("source");
    out.system_id = o->str_opt("system_id", valid_system_id, "system_id");
    out.title = o->str("title", valid_title, "title");
    out.sort_title = o->str("sort_title", valid_title, "sort_title");
    out.year = o->small_int_opt("year", 1950, 2100);
    out.cover_sha256 = o->str_opt("cover_sha256", valid_sha256, "cover_sha256");
    auto flags = o->array_opt("flags", kMaxGameFlags, [](const json::value& e, const std::string& p) {
        if (!e.is_string()) {
            invalid(p, "oczekiwano napisu");
        }
        const auto f = parse<GameFlag>(std::string_view{e.get_string()});
        if (!f) {
            invalid(p, "nieznana wartość wyliczenia");
        }
        return *f;
    });
    if (flags) {
        auto sorted = *flags;
        std::ranges::sort(sorted);
        if (std::ranges::adjacent_find(sorted) != sorted.end()) {
            invalid(child_pointer(ptr, "flags"), "powtórzone elementy");
        }
        out.flags = std::move(*flags);
    }
    if (const json::value* genres = o->find("genres")) {
        out.genres = read_unique_strings(*genres, child_pointer(ptr, "genres"), 16, valid_genre);
    }
    out.players = o->small_int_opt("players", 1, 1000);
    out.developer = o->str_opt("developer", valid_title, "developer");
    if (const json::value* regions = o->find("regions")) {
        out.regions = read_unique_strings(*regions, child_pointer(ptr, "regions"), 16, valid_genre);
    }
    out.size = o->id_opt("size");
    out.rev = o->id("rev");
    o.done();
    return out;
}

MediaRef read_media_ref(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"kind", "sha256", "mime", "w", "h", "animated", "variants"});
    MediaRef out;
    out.kind = o->enum_of<MediaKind>("kind");
    out.sha256 = o->str("sha256", valid_sha256, "sha256");
    out.mime = o->str(
        "mime",
        +[](std::string_view s) noexcept {
            return s == "image/webp" || s == "image/png" || s == "image/jpeg";
        },
        "mime");
    out.w = o->small_int("w", 1, 16384);
    out.h = o->small_int("h", 1, 16384);
    out.animated = o->boolean("animated");
    out.variants = o->array("variants", kMaxMediaVariants, [](const json::value& e, const std::string& p) {
        if (!e.is_string()) {
            invalid(p, "oczekiwano napisu");
        }
        const auto variant = parse<MediaVariant>(std::string_view{e.get_string()});
        if (!variant) {
            invalid(p, "nieznana wartość wyliczenia");
        }
        return *variant;
    });
    auto sorted = out.variants;
    std::ranges::sort(sorted);
    if (std::ranges::adjacent_find(sorted) != sorted.end()) {
        invalid(child_pointer(ptr, "variants"), "powtórzone elementy");
    }
    o.done();
    return out;
}

DescriptionSpan read_span(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"t", "b", "i"});
    DescriptionSpan out;
    out.t = o->str("t", valid_span_text, "t");
    out.b = o->find("b") != nullptr && o->boolean_value("b");
    out.i = o->find("i") != nullptr && o->boolean_value("i");
    o.done();
    return out;
}

DescriptionBlock read_block(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"type", "spans"});
    DescriptionBlock out;
    out.type = o->enum_of<DescriptionBlockType>("type");
    out.spans = o->array("spans", kMaxDescriptionSpans, read_span);
    if (out.spans.empty()) {
        invalid(child_pointer(ptr, "spans"), "blok bez tekstu");
    }
    o.done();
    return out;
}

std::vector<DescriptionBlock> read_blocks(const json::value& v, const std::string& ptr) {
    const json::array* arr = v.if_array();
    if (arr == nullptr) {
        invalid(ptr, "oczekiwano tablicy");
    }
    if (arr->size() > kMaxDescriptionBlocks) {
        invalid(ptr, "za dużo elementów");
    }
    std::vector<DescriptionBlock> out;
    out.reserve(arr->size());
    for (std::size_t i = 0; i < arr->size(); ++i) {
        out.push_back(read_block((*arr)[i], index_pointer(ptr, i)));
    }
    return out;
}

std::vector<std::string> read_unique_strings(const json::value& v, const std::string& ptr, std::size_t max,
                                             bool (*valid)(std::string_view) noexcept) {
    const json::array* arr = v.if_array();
    if (arr == nullptr || arr->size() > max) {
        invalid(ptr, arr == nullptr ? "oczekiwano tablicy" : "za dużo elementów");
    }
    std::vector<std::string> out;
    out.reserve(arr->size());
    for (std::size_t i = 0; i < arr->size(); ++i) {
        const json::value& e = (*arr)[i];
        if (!e.is_string() || !valid(std::string_view{e.get_string()})) {
            invalid(index_pointer(ptr, i), "niepoprawna wartość");
        }
        out.emplace_back(e.get_string());
    }
    return out;
}

void require_empty_array(Obj& o, std::string_view key) {
    const json::value& v = o.child(key);
    const json::array* arr = v.if_array();
    if (arr == nullptr || !arr->empty()) {
        invalid(child_pointer(o.pointer(), key), "elementy tej tablicy nie są jeszcze obsługiwane");
    }
}

bool valid_problem_type(std::string_view s) noexcept {
    constexpr std::string_view prefix = "urn:es:problem:";
    if (!s.starts_with(prefix) || s.size() > 64) {
        return false;
    }
    const std::string_view tail = s.substr(prefix.size());
    return !tail.empty() && tail.size() <= 32 &&
           std::ranges::all_of(tail, [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
}

// ------------------------------------------------------------------------------------------------
// serializacja
json::value to_value(const UserSelf& v) {
    return json::object{{"id", v.id}, {"login", v.login}, {"role", std::string(to_string(v.role))}};
}

json::value to_value(const Device& v) {
    json::object o{{"id", v.id},
                   {"name", v.name},
                   {"state", std::string(to_string(v.state))},
                   {"created_at", v.created_at},
                   {"current", v.current}};
    if (v.last_seen) {
        o["last_seen"] = *v.last_seen;
    }
    if (v.revoked_at) {
        o["revoked_at"] = *v.revoked_at;
    }
    return o;
}

json::value to_value(const EnrollRequestInfo& v) {
    return json::object{{"id", v.id},
                        {"user_id", v.user_id},
                        {"login", v.login},
                        {"device_name", v.device_name},
                        {"created_at", v.created_at},
                        {"expires_at", v.expires_at},
                        {"state", std::string(to_string(v.state))}};
}

json::value to_value(const PackageVersionRef& v) {
    return json::object{{"package", v.package}, {"index_sha256", v.index_sha256}};
}

// ----------------------------------------------------------------------- panel lokalny (admin-local.yaml)
bool valid_steam_id64(std::string_view s) noexcept {
    return s.size() == 17 && all_of_chars(s, [](char c) noexcept { return c >= '0' && c <= '9'; });
}
bool valid_secret_value(std::string_view s) noexcept {
    return !s.empty() && s.size() <= kMaxSecretValue &&
           std::ranges::none_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}
bool valid_enroll_uri(std::string_view s) noexcept {
    return s.starts_with("esn-enroll:?") && s.size() <= 1024 && no_controls(s);
}
bool valid_gog_login_id(std::string_view s) noexcept {
    return s.size() == 22 && all_of_chars(s, is_base64url);
}
bool valid_gog_auth_url(std::string_view s) noexcept {
    return s.starts_with("https://auth.gog.com/") && s.size() <= 2048 && no_controls(s);
}
bool valid_gog_redirect_url(std::string_view s) noexcept {
    return s.starts_with("https://embed.gog.com/on_login_success?") && s.size() <= 4096 && no_controls(s);
}
bool valid_gog_last_error(std::string_view s) noexcept {
    return s.size() <= 512 && no_controls(s);
}
bool valid_gog_code(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 2048 &&
           all_of_chars(s, [](char c) noexcept { return is_base64url(c) || c == '.' || c == '~'; });
}
bool valid_gog_detail(std::string_view s) noexcept {
    return s.size() <= 256 && no_controls(s);
}
// `ServerAbsPath`: `C:\…`, UNC `\\host\share\…` albo `/…`; bez `.`/`..`, `:` tylko po literze dysku.
bool valid_server_abs_path(std::string_view s) noexcept {
    if (s.empty() || s.size() > 1024 || !no_controls(s)) {
        return false;
    }
    const bool drive = s.size() >= 3 && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
                       s[1] == ':' && s[2] == '\\';
    if (!drive && !s.starts_with("\\\\") && !s.starts_with('/')) {
        return false;
    }
    const std::string_view rest = drive ? s.substr(2) : s;
    if (rest.find_first_of(":<>\"|?*") != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= rest.size()) {
        const std::size_t end = std::min(rest.find_first_of("\\/", start), rest.size());
        const std::string_view seg = rest.substr(start, end - start);
        if (seg == "." || seg == "..") {
            return false;
        }
        start = end + 1;
    }
    return true;
}
bool valid_page_cursor(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 256 && all_of_chars(s, is_base64url);
}

json::value opt_value(const std::optional<std::int64_t>& v) {
    return v ? json::value(*v) : json::value(nullptr);
}
json::value opt_value(const std::optional<std::string>& v) {
    return v ? json::value(*v) : json::value(nullptr);
}

bool valid_job_target(std::string_view s) noexcept {
    const bool digits =
        !s.empty() && s.size() <= 16 && all_of_chars(s, [](char c) noexcept { return c >= '0' && c <= '9'; });
    const bool name = !s.empty() && s.size() <= 32 && all_of_chars(s, [](char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
    return digits || name;
}
}  // namespace

bool valid_job_phase(std::string_view s) noexcept {
    return s.size() <= 32 && std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ' ' || c == '.';
           });
}

namespace {

bool valid_job_detail(std::string_view s) noexcept {
    return s.size() <= 4096;
}
bool valid_stored_job_target(std::string_view s) noexcept {
    return s.size() <= 128;
}

Job read_job(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr,
            {"id", "kind", "target", "state", "priority", "attempts", "next_run_at", "progress", "error",
             "created_at", "updated_at"});
    Job out;
    out.id = o->id("id");
    out.kind = o->enum_of<ServerJobKind>("kind");
    o->require_present("target");
    out.target = o->str_opt("target", valid_stored_job_target, "target");
    out.state = o->enum_of<ServerJobState>("state");
    out.priority = o->small_int("priority", -1, 100);
    out.attempts = o->small_int("attempts", 0, 1000);
    out.next_run_at = o->unix_ms_opt("next_run_at");
    {
        Scope p(o->child("progress"), child_pointer(ptr, "progress"), {"done", "total", "phase"});
        out.progress_done = p->unix_ms("done");
        out.progress_total = p->unix_ms("total");
        p->require_present("phase");
        out.progress_phase = p->str_opt("phase", valid_job_phase, "phase");
        p.done();
    }
    if (const json::value* e = o->find("error")) {
        Scope eo(*e, child_pointer(ptr, "error"), {"code", "detail"});
        JobError err;
        err.code = eo->enum_of<ErrorCode>("code");
        err.detail = eo->str_opt("detail", valid_job_detail, "detail");
        eo.done();
        out.error = std::move(err);
    }
    out.created_at = o->unix_ms("created_at");
    out.updated_at = o->unix_ms("updated_at");
    o.done();
    return out;
}

json::value to_value(const Job& v) {
    json::value error = nullptr;
    if (v.error) {
        json::object e{{"code", std::string(to_string(v.error->code))}};
        if (v.error->detail) {
            e["detail"] = *v.error->detail;
        }
        error = std::move(e);
    }
    return json::object{{"id", v.id},
                        {"kind", std::string(to_string(v.kind))},
                        {"target", opt_value(v.target)},
                        {"state", std::string(to_string(v.state))},
                        {"priority", v.priority},
                        {"attempts", v.attempts},
                        {"next_run_at", opt_value(v.next_run_at)},
                        {"progress", json::object{{"done", v.progress_done},
                                                  {"total", v.progress_total},
                                                  {"phase", opt_value(v.progress_phase)}}},
                        {"error", std::move(error)},
                        {"created_at", v.created_at},
                        {"updated_at", v.updated_at}};
}

// Obiekt ustawień: tylko klucze z `kSettings`, wartości w zakresie; `allow_null` dla `SettingsPatch`.
template <class Map>
Map read_settings(const json::value& v, const std::string& ptr, bool allow_null) {
    const json::object* obj = v.if_object();
    if (obj == nullptr) {
        invalid(ptr, "oczekiwano obiektu");
    }
    Map out;
    for (const auto& kv : *obj) {
        const std::string key(kv.key());
        const SettingSpec* spec = setting_spec(key);
        const std::string p = child_pointer(ptr, key);
        if (spec == nullptr) {
            invalid(p, "nieznany klucz ustawienia");
        }
        if (kv.value().is_null()) {
            if (!allow_null) {
                invalid(p, "oczekiwano liczby całkowitej");
            }
            if constexpr (std::is_same_v<typename Map::mapped_type, std::optional<int>>) {
                out[key] = std::nullopt;
            }
            continue;
        }
        if (!kv.value().is_int64() || kv.value().get_int64() < spec->min ||
            kv.value().get_int64() > spec->max) {
            invalid(p, "liczba poza zakresem");
        }
        out[key] = static_cast<int>(kv.value().get_int64());
    }
    return out;
}

json::object settings_value(const Settings& s) {
    json::object o;
    for (const auto& [k, v] : s) {
        o[k] = v;
    }
    return o;
}

AdminUser read_admin_user(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "login", "role", "steam_id64", "created_at", "disabled_at", "devices"});
    AdminUser out;
    out.id = o->id("id");
    out.login = o->str("login", valid_login, "login");
    out.role = o->enum_of<UserRole>("role");
    o->require_present("steam_id64");
    out.steam_id64 = o->str_opt("steam_id64", valid_steam_id64, "steam_id64");
    out.created_at = o->unix_ms("created_at");
    o->require_present("disabled_at");
    out.disabled_at = o->unix_ms_opt("disabled_at");
    out.devices = o->small_int("devices", 0, 64);
    o.done();
    return out;
}

json::value to_value(const AdminUser& v) {
    return json::object{{"id", v.id},
                        {"login", v.login},
                        {"role", std::string(to_string(v.role))},
                        {"steam_id64", opt_value(v.steam_id64)},
                        {"created_at", v.created_at},
                        {"disabled_at", opt_value(v.disabled_at)},
                        {"devices", v.devices}};
}

EnrollCodeInfo read_enroll_code_info(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "user_id", "created_at", "expires_at", "used_at"});
    EnrollCodeInfo out;
    out.id = o->id("id");
    out.user_id = o->id("user_id");
    out.created_at = o->unix_ms("created_at");
    out.expires_at = o->unix_ms("expires_at");
    o->require_present("used_at");
    out.used_at = o->unix_ms_opt("used_at");
    o.done();
    return out;
}

json::value to_value(const EnrollCodeInfo& v) {
    return json::object{{"id", v.id},
                        {"user_id", v.user_id},
                        {"created_at", v.created_at},
                        {"expires_at", v.expires_at},
                        {"used_at", opt_value(v.used_at)}};
}

WebInviteInfo read_web_invite(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "email", "login", "expires_at"});
    WebInviteInfo out;
    out.id = o->id("id");
    out.email = o->str("email", valid_title, "email");
    o->require_present("login");
    out.login = o->str_opt("login", valid_login, "login");
    out.expires_at = o->unix_ms("expires_at");
    o.done();
    return out;
}

json::value to_value(const WebInviteInfo& v) {
    return json::object{
        {"id", v.id}, {"email", v.email}, {"login", opt_value(v.login)}, {"expires_at", v.expires_at}};
}

WebLinkInfo read_web_link(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"user_id", "login", "email"});
    WebLinkInfo out;
    out.user_id = o->id("user_id");
    out.login = o->str("login", valid_login, "login");
    out.email = o->str("email", valid_title, "email");
    o.done();
    return out;
}

json::value to_value(const WebLinkInfo& v) {
    return json::object{{"user_id", v.user_id}, {"login", v.login}, {"email", v.email}};
}

LibraryRoot read_library_root(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr,
            {"id", "kind", "path", "label", "system_hint", "io_threads", "scan_interval_h", "files", "games",
             "files_missing", "systems", "unknown", "last_scan_at"});
    LibraryRoot out;
    out.id = o->id("id");
    out.kind = o->enum_of<LibraryRootKind>("kind");
    out.path = o->str("path", valid_server_abs_path, "path");
    out.label = o->str("label", valid_display_text, "label");
    out.system_hint = o->str_opt("system_hint", valid_system_id, "system_hint");
    out.io_threads = o->small_int("io_threads", 1, 4);
    out.scan_interval_h = o->small_int_opt("scan_interval_h", 1, 168);
    out.files = o->small_int("files", 0, 2'000'000'000);
    out.games = o->small_int("games", 0, 2'000'000'000);
    out.files_missing = o->small_int_opt("files_missing", 0, 2'000'000'000).value_or(0);
    const auto system_id = [](const json::value& e, const std::string& p) {
        if (!e.is_string() || !valid_system_id(std::string_view(e.get_string()))) {
            invalid(p, "oczekiwano identyfikatora systemu");
        }
        return std::string(e.get_string());
    };
    const auto folder = [](const json::value& e, const std::string& p) {
        if (!e.is_string() || !valid_display_text(std::string_view(e.get_string()))) {
            invalid(p, "oczekiwano nazwy folderu");
        }
        return std::string(e.get_string());
    };
    out.systems = o->array_opt("systems", kMaxRootSystems, system_id).value_or(std::vector<std::string>{});
    out.unknown = o->array_opt("unknown", kMaxRootSystems, folder).value_or(std::vector<std::string>{});
    out.last_scan_at = o->unix_ms_opt("last_scan_at");
    o.done();
    return out;
}

json::value to_value(const LibraryRoot& v) {
    json::object o{{"id", v.id},
                   {"kind", std::string(to_string(v.kind))},
                   {"path", v.path},
                   {"label", v.label},
                   {"system_hint", opt_value(v.system_hint)},
                   {"io_threads", v.io_threads},
                   {"files", v.files},
                   {"games", v.games},
                   {"files_missing", v.files_missing},
                   {"systems", json::array(v.systems.begin(), v.systems.end())},
                   {"unknown", json::array(v.unknown.begin(), v.unknown.end())},
                   {"last_scan_at", opt_value(v.last_scan_at)}};
    if (v.scan_interval_h) {
        o["scan_interval_h"] = *v.scan_interval_h;
    }
    return o;
}

AdminDevice read_admin_device(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"id", "user_id", "login", "name", "state", "created_at", "last_seen", "revoked_at"});
    AdminDevice out;
    out.id = o->id("id");
    out.user_id = o->id("user_id");
    out.login = o->str("login", valid_login, "login");
    out.name = o->str("name", valid_device_name, "nazwa urządzenia");
    out.state = o->enum_of<DeviceState>("state");
    out.created_at = o->unix_ms("created_at");
    out.last_seen = o->unix_ms_opt("last_seen");
    out.revoked_at = o->unix_ms_opt("revoked_at");
    o.done();
    return out;
}

json::value to_value(const AdminDevice& v) {
    return json::object{{"id", v.id},
                        {"user_id", v.user_id},
                        {"login", v.login},
                        {"name", v.name},
                        {"state", std::string(to_string(v.state))},
                        {"created_at", v.created_at},
                        {"last_seen", opt_value(v.last_seen)},
                        {"revoked_at", opt_value(v.revoked_at)}};
}

SecretStatus read_secret_status(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"name", "set", "updated_at"});
    SecretStatus out;
    out.name = o->enum_of<SecretName>("name");
    out.set = o->boolean("set");
    o->require_present("updated_at");
    out.updated_at = o->unix_ms_opt("updated_at");
    o.done();
    return out;
}

json::value to_value(const SecretStatus& v) {
    return json::object{
        {"name", std::string(to_string(v.name))}, {"set", v.set}, {"updated_at", opt_value(v.updated_at)}};
}

json::value to_value(const LibraryItem& v) {
    json::object o{{"id", v.id},
                   {"source", std::string(to_string(v.source))},
                   {"title", v.title},
                   {"sort_title", v.sort_title},
                   {"rev", v.rev}};
    if (v.system_id) {
        o["system_id"] = *v.system_id;
    }
    if (v.year) {
        o["year"] = *v.year;
    }
    if (v.cover_sha256) {
        o["cover_sha256"] = *v.cover_sha256;
    }
    if (!v.flags.empty()) {
        json::array flags;
        flags.reserve(v.flags.size());
        for (const GameFlag f : v.flags) {
            flags.emplace_back(std::string(to_string(f)));
        }
        o["flags"] = std::move(flags);
    }
    if (!v.genres.empty()) {
        o["genres"] = json::array(v.genres.begin(), v.genres.end());
    }
    if (v.players) {
        o["players"] = *v.players;
    }
    if (v.developer) {
        o["developer"] = *v.developer;
    }
    if (!v.regions.empty()) {
        o["regions"] = json::array(v.regions.begin(), v.regions.end());
    }
    if (v.size) {
        o["size"] = *v.size;
    }
    return o;
}

json::value blocks_value(const std::vector<DescriptionBlock>& blocks) {
    json::array arr;
    arr.reserve(blocks.size());
    for (const DescriptionBlock& b : blocks) {
        json::array spans;
        spans.reserve(b.spans.size());
        for (const DescriptionSpan& s : b.spans) {
            json::object span{{"t", s.t}};
            if (s.b) {
                span["b"] = true;
            }
            if (s.i) {
                span["i"] = true;
            }
            spans.emplace_back(std::move(span));
        }
        arr.emplace_back(json::object{{"type", std::string(to_string(b.type))}, {"spans", std::move(spans)}});
    }
    return arr;
}

json::array media_value(const std::vector<MediaRef>& items) {
    json::array arr;
    arr.reserve(items.size());
    for (const MediaRef& m : items) {
        json::array variants;
        for (const MediaVariant mv : m.variants) {
            variants.emplace_back(std::string(to_string(mv)));
        }
        arr.emplace_back(json::object{{"kind", std::string(to_string(m.kind))},
                                      {"sha256", m.sha256},
                                      {"mime", m.mime},
                                      {"w", m.w},
                                      {"h", m.h},
                                      {"animated", m.animated},
                                      {"variants", std::move(variants)}});
    }
    return arr;
}

json::array strings_value(const std::vector<std::string>& items) {
    json::array arr;
    arr.reserve(items.size());
    for (const std::string& s : items) {
        arr.emplace_back(s);
    }
    return arr;
}

// Liczba całkowita zapytania: same cyfry, bez zer wiodących (poza "0"), ≤ 16 cyfr.
std::optional<std::int64_t> query_int(std::string_view s) noexcept {
    if (s.empty() || s.size() > 16 || (s.size() > 1 && s.front() == '0') ||
        !std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    std::int64_t v = 0;
    for (const char c : s) {
        v = (v * 10) + (c - '0');
    }
    return v;
}

std::unexpected<ApiError> query_error(ErrorCode code, std::string pointer, std::string reason) {
    return std::unexpected(ApiError{code, std::move(pointer), std::move(reason)});
}

template <class T>
json::array items_of(const std::vector<T>& items) {
    json::array arr;
    arr.reserve(items.size());
    for (const T& item : items) {
        arr.push_back(to_value(item));
    }
    return arr;
}

std::string dump(const json::value& v) {
    return json::serialize(v);
}

std::string_view truncate_utf8(std::string_view s, std::size_t max_bytes) noexcept {
    if (s.size() <= max_bytes) {
        return s;
    }
    std::size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0U) == 0x80U) {
        --n;  // nie tnij w środku znaku
    }
    return s.substr(0, n);
}

}  // namespace

// ------------------------------------------------------------------------------------------------ zdarzenia
namespace {

std::string read_game_key(const json::value& e, const std::string& p) {
    if (!e.is_string() || !valid_game_key(std::string_view(e.get_string()))) {
        invalid(p, "oczekiwano klucza gry");
    }
    return std::string(e.get_string());
}

std::int64_t read_id(const json::value& e, const std::string& p) {
    if (!e.is_int64() || e.get_int64() < 1 || e.get_int64() > kMaxId) {
        invalid(p, "oczekiwano Id64");
    }
    return e.get_int64();
}

EventData read_event_data(EventType type, const json::value& v) {
    switch (type) {
        case EventType::hello: {
            Scope o(v, "/data",
                    {"server_id", "server_rev", "api", "heartbeat_s", "device_id", "user", "zone",
                     "token_expires_at"});
            HelloEvent h;
            h.server_id = o->str("server_id", valid_server_id, "server_id");
            h.server_rev = o->unix_ms("server_rev");
            (void)o->small_int("api", kApiVersion, kApiVersion);
            (void)o->small_int("heartbeat_s", kHeartbeatS, kHeartbeatS);
            h.device_id = o->id("device_id");
            {
                Scope u(o->child("user"), "/data/user", {"id", "role"});
                h.user_id = u->id("id");
                h.role = u->enum_of<UserRole>("role");
                u.done();
            }
            h.zone = o->enum_of<NetworkZone>("zone");
            h.token_expires_at = o->unix_ms("token_expires_at");
            o.done();
            return h;
        }
        case EventType::auth: {
            Scope o(v, "/data", {"access_token"});
            AuthEvent a;
            a.access_token = o->str("access_token", valid_access_token, "access_token");
            o.done();
            return a;
        }
        case EventType::ping:
        case EventType::pong: {
            Scope o(v, "/data", {"t"});
            const std::int64_t t = o->unix_ms("t");
            o.done();
            return type == EventType::ping ? EventData{PingEvent{t}} : EventData{PongEvent{t}};
        }
        case EventType::library_delta: {
            Scope o(v, "/data", {"from_rev", "rev", "upserts", "deletes"});
            LibraryDeltaEvent d;
            d.from_rev = o->unix_ms("from_rev");
            d.rev = o->unix_ms("rev");
            d.upserts = o->array("upserts", kMaxDeltaUpserts, read_library_item);
            d.deletes = o->array("deletes", kMaxDeltaDeletes, read_game_key);
            o.done();
            if (d.rev <= d.from_rev) {
                invalid("/data/rev", "rev musi być większe od from_rev");
            }
            return d;
        }
        case EventType::library_resync_hint: {
            Scope o(v, "/data", {"rev", "reason"});
            ResyncHintEvent r;
            r.rev = o->unix_ms("rev");
            r.reason = o->enum_of<ResyncReason>("reason");
            o.done();
            return r;
        }
        case EventType::device_revoked: {
            Scope o(v, "/data", {"device_id"});
            DeviceRevokedEvent d;
            d.device_id = o->id("device_id");
            o.done();
            return d;
        }
        case EventType::job_progress: {
            Scope o(v, "/data",
                    {"job_id", "kind", "state", "done", "total", "phase", "target", "next_run_at"});
            JobProgressEvent j;
            j.job_id = o->id("job_id");
            j.kind = o->enum_of<ServerJobKind>("kind");
            j.state = o->enum_of<ServerJobState>("state");
            j.done = o->unix_ms("done");
            j.total = o->unix_ms("total");
            o->require_present("phase");
            j.phase = o->str_opt("phase", valid_job_phase, "phase");
            o->require_present("target");
            j.target = o->str_opt("target", valid_stored_job_target, "target");
            j.next_run_at = o->unix_ms("next_run_at");
            o.done();
            return j;
        }
        case EventType::gog_auth_required: {
            Scope o(v, "/data", {"since", "detail"});
            GogAuthRequiredEvent e;
            e.since = o->unix_ms("since");
            o->require_present("detail");
            e.detail = o->str_opt("detail", valid_gog_detail, "detail");
            o.done();
            return e;
        }
        case EventType::device_enroll_requested: {
            Scope o(v, "/data", {"request_id", "login", "device_name", "expires_at"});
            EnrollRequestedEvent e;
            e.request_id = o->id("request_id");
            e.login = o->str("login", valid_login, "login");
            e.device_name = o->str("device_name", valid_device_name, "nazwa urządzenia");
            e.expires_at = o->unix_ms("expires_at");
            o.done();
            return e;
        }
        default:
            invalid("/type", "zdarzenie nieobsługiwane w tym kanale");
    }
}

json::value event_value(const EventData& data) {
    return std::visit(
        [](const auto& e) -> json::value {
            using E = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<E, HelloEvent>) {
                return json::object{
                    {"server_id", e.server_id},
                    {"server_rev", e.server_rev},
                    {"api", kApiVersion},
                    {"heartbeat_s", kHeartbeatS},
                    {"device_id", e.device_id},
                    {"user", json::object{{"id", e.user_id}, {"role", std::string(to_string(e.role))}}},
                    {"zone", std::string(to_string(e.zone))},
                    {"token_expires_at", e.token_expires_at}};
            } else if constexpr (std::is_same_v<E, AuthEvent>) {
                return json::object{{"access_token", e.access_token}};
            } else if constexpr (std::is_same_v<E, PingEvent> || std::is_same_v<E, PongEvent>) {
                return json::object{{"t", e.t}};
            } else if constexpr (std::is_same_v<E, LibraryDeltaEvent>) {
                json::array deletes;
                deletes.reserve(e.deletes.size());
                for (const std::string& id : e.deletes) {
                    deletes.emplace_back(id);
                }
                return json::object{{"from_rev", e.from_rev},
                                    {"rev", e.rev},
                                    {"upserts", items_of(e.upserts)},
                                    {"deletes", std::move(deletes)}};
            } else if constexpr (std::is_same_v<E, ResyncHintEvent>) {
                return json::object{{"rev", e.rev}, {"reason", std::string(to_string(e.reason))}};
            } else if constexpr (std::is_same_v<E, JobProgressEvent>) {
                return json::object{{"job_id", e.job_id},
                                    {"kind", std::string(to_string(e.kind))},
                                    {"state", std::string(to_string(e.state))},
                                    {"done", e.done},
                                    {"total", e.total},
                                    {"phase", opt_value(e.phase)},
                                    {"target", e.target ? json::value(*e.target) : json::value(nullptr)},
                                    {"next_run_at", e.next_run_at}};
            } else if constexpr (std::is_same_v<E, GogAuthRequiredEvent>) {
                return json::object{{"since", e.since}, {"detail", opt_value(e.detail)}};
            } else if constexpr (std::is_same_v<E, EnrollRequestedEvent>) {
                return json::object{{"request_id", e.request_id},
                                    {"login", e.login},
                                    {"device_name", e.device_name},
                                    {"expires_at", e.expires_at}};
            } else {
                return json::object{{"device_id", e.device_id}};
            }
        },
        data);
}

}  // namespace

EventType type_of(const EventData& data) noexcept {
    switch (data.index()) {
        case 0:
            return EventType::hello;
        case 1:
            return EventType::auth;
        case 2:
            return EventType::ping;
        case 3:
            return EventType::pong;
        case 4:
            return EventType::library_delta;
        case 5:
            return EventType::library_resync_hint;
        case 7:
            return EventType::job_progress;
        case 8:
            return EventType::device_enroll_requested;
        case 9:
            return EventType::gog_auth_required;
        default:
            return EventType::device_revoked;
    }
}

std::string event_data(const EventData& data) {
    return dump(event_value(data));
}

std::string wrap_event(EventType type, std::int64_t seq, std::string_view data_json) {
    std::string out;
    out.reserve(data_json.size() + 64);
    out += R"({"type":")";
    out += to_string(type);  // nazwy typów to [a-z._], bez znaków do ucieczki
    out += R"(","seq":)";
    out += std::to_string(seq);
    out += R"(,"data":)";
    out += data_json;
    out += '}';
    return out;
}

std::string to_json(const EventFrame& frame) {
    return wrap_event(type_of(frame.data), frame.seq, event_data(frame.data));
}

ParseResult<EventFrame> parse_event_frame(std::string_view text, std::size_t max_bytes) noexcept {
    return parse_dto<EventFrame>(text, max_bytes, [](const json::value& v) {
        Scope o(v, "", {"type", "seq", "data"});
        EventFrame out;
        const auto known = +[](std::string_view s) noexcept { return s.size() <= 64; };
        const std::string type_name = o->str("type", known, "type");
        const auto type = parse<EventType>(type_name);
        if (!type) {
            invalid("/type", "nieznany typ zdarzenia");
        }
        out.seq = o->id("seq");
        out.data = read_event_data(*type, o->child("data"));
        o.done();
        return out;
    });
}

// ================================================================================================ problem
Problem make_problem(ErrorCode code, std::string_view detail, std::string_view instance) {
    Problem p;
    p.code = code;
    p.type = "urn:es:problem:" + std::string(to_string(code));
    p.title = std::string(to_string(code));
    p.status = http_status(code);
    if (!detail.empty()) {
        p.detail = std::string(truncate_utf8(detail, 1024));
    }
    if (!instance.empty()) {
        p.instance = std::string(truncate_utf8(instance, 64));
    }
    return p;
}

Problem make_problem(const ApiError& error, std::string_view instance) {
    Problem p = make_problem(error.code, error.reason, instance);
    p.errors = std::vector<ProblemError>{ProblemError{std::string(truncate_utf8(error.pointer, 256)),
                                                      std::string(truncate_utf8(error.reason, 256))}};
    return p;
}

// ================================================================================================ pakiety
namespace {

constexpr bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}
constexpr bool is_lower_ident(char c) noexcept {
    return (c >= 'a' && c <= 'z') || is_digit(c) || c == '_';
}

bool chars_in(std::string_view s, std::size_t max, bool (*pred)(char) noexcept) noexcept {
    return !s.empty() && s.size() <= max && all_of_chars(s, pred);
}

// `<nazwa>:(stable|nightly)` emulatorów i rdzeni.
bool channel_id(std::string_view rest, std::size_t max_name) noexcept {
    const auto colon = rest.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view channel = rest.substr(colon + 1);
    return chars_in(rest.substr(0, colon), max_name, is_lower_ident) &&
           (channel == "stable" || channel == "nightly");
}

}  // namespace

std::string clean_text(std::string_view s, std::size_t max) {
    std::string out;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < s.size() && kept < max;) {
        const auto lead = static_cast<unsigned char>(s[i]);
        const std::size_t len = lead < 0x80U                     ? 1
                                : lead >= 0xC2U && lead <= 0xDFU ? 2
                                : lead >= 0xE0U && lead <= 0xEFU ? 3
                                : lead >= 0xF0U && lead <= 0xF4U ? 4
                                                                 : 0;
        const std::string_view cp = len == 0 ? std::string_view{} : s.substr(i, len);
        const auto second = cp.size() > 1 ? static_cast<unsigned char>(cp[1]) : 0U;
        const bool ok =
            len != 0 && cp.size() == len &&
            std::ranges::all_of(cp.substr(1),
                                [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U; }) &&
            // za długi zapis, połówki par UTF-16 i punkty powyżej U+10FFFF
            !(lead == 0xE0U && second < 0xA0U) && !(lead == 0xEDU && second > 0x9FU) &&
            !(lead == 0xF0U && second < 0x90U) && !(lead == 0xF4U && second > 0x8FU);
        if (ok && no_controls(cp)) {
            out += cp;
            ++kept;
        }
        i += ok ? len : 1;
    }
    return out;
}

bool valid_game_key(std::string_view s) noexcept {
    if (s.starts_with("emu:")) {  // `emu:<system>:<16 znaków szesnastkowych>` (6b-10a)
        const std::string_view rest = s.substr(4);
        const std::size_t colon = rest.find(':');
        return colon != std::string_view::npos && chars_in(rest.substr(0, colon), 32, is_lower_ident) &&
               rest.size() - colon - 1 == 16 && std::ranges::all_of(rest.substr(colon + 1), [](char c) {
                   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
               });
    }
    for (const std::string_view prefix : {std::string_view("gog:"), std::string_view("steam:")}) {
        if (s.starts_with(prefix)) {
            const std::string_view n = s.substr(prefix.size());
            return !n.empty() && n.size() <= 20 && n.front() != '0' &&
                   std::ranges::all_of(n, [](char c) { return c >= '0' && c <= '9'; });
        }
    }
    return false;
}

bool valid_package_id(PackageKind kind, std::string_view id) noexcept {
    // Wyrażenia C-24 (es-manifest-v1 §4).
    const auto after = [id](std::string_view prefix) {
        return id.starts_with(prefix) ? id.substr(prefix.size()) : std::string_view{};
    };
    switch (kind) {
        case PackageKind::gog_game:
            return chars_in(after("gog:"), 20, is_digit);
        case PackageKind::gog_extras:
            return chars_in(after("gogx:"), 20, is_digit);
        case PackageKind::gog_redist:
            return chars_in(after("gogr:"), 64, is_base64url);
        case PackageKind::rom:
            return chars_in(after("rom:"), 20, is_digit);
        case PackageKind::emulator:
            return channel_id(after("emu:"), 32);
        case PackageKind::emu_core:
            return channel_id(after("core:"), 64);
        case PackageKind::bios_set:
            return chars_in(after("bios:"), 32, is_lower_ident);
        case PackageKind::client_app:
            return id == "client:windows";
    }
    return false;
}

std::optional<PackageKind> package_kind_of(std::string_view id) noexcept {
    const std::string_view prefix = id.substr(0, id.find(':'));
    std::optional<PackageKind> kind;
    if (prefix == "gog") {
        kind = PackageKind::gog_game;
    } else if (prefix == "gogx") {
        kind = PackageKind::gog_extras;
    } else if (prefix == "gogr") {
        kind = PackageKind::gog_redist;
    } else if (prefix == "rom") {
        kind = PackageKind::rom;
    } else if (prefix == "emu") {
        kind = PackageKind::emulator;
    } else if (prefix == "core") {
        kind = PackageKind::emu_core;
    } else if (prefix == "bios") {
        kind = PackageKind::bios_set;
    } else if (prefix == "client") {
        kind = PackageKind::client_app;
    }
    return kind && valid_package_id(*kind, id) ? kind : std::nullopt;
}

namespace {

bool valid_package_ref_id(std::string_view s) noexcept {
    return package_kind_of(s).has_value();
}

PackageVersionRef read_package_version_ref(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"package", "index_sha256"});
    PackageVersionRef out;
    out.package = o->str("package", valid_package_ref_id, "id pakietu");
    out.index_sha256 = o->str("index_sha256", valid_sha256, "index_sha256");
    o.done();
    return out;
}

}  // namespace

ParseResult<UpdateCheckRequest> parse_update_check_request(std::string_view body) noexcept {
    return parse_dto<UpdateCheckRequest>(
        body, request_limit(RouteId::checkUpdates), [](const json::value& v) {
            Scope o(v, "", {"items"});
            UpdateCheckRequest out;
            out.items = o->array("items", kMaxUpdateCheckItems, read_package_version_ref);
            if (out.items.empty()) {
                invalid("/items", "co najmniej jeden pakiet");
            }
            std::unordered_set<std::string_view> seen;
            for (std::size_t i = 0; i < out.items.size(); ++i) {
                if (!seen.insert(out.items[i].package).second) {
                    invalid(index_pointer("/items", i), "powtórzony pakiet");
                }
            }
            o.done();
            return out;
        });
}

ParseResult<UpdateCheckResponse> parse_update_check_response(std::string_view body) noexcept {
    return parse_dto<UpdateCheckResponse>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"changed", "gone"});
        UpdateCheckResponse out;
        out.changed = o->array("changed", kMaxUpdateCheckItems, read_package_version_ref);
        out.gone = read_unique_strings(o->child("gone"), "/gone", kMaxUpdateCheckItems, valid_package_ref_id);
        o.done();
        return out;
    });
}

std::string to_json(const UpdateCheckRequest& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

std::string to_json(const UpdateCheckResponse& v) {
    return dump(json::object{{"changed", items_of(v.changed)}, {"gone", strings_value(v.gone)}});
}

namespace {

PlaySession read_play_session(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"client_session_id", "game_id", "started_at", "ended_at"});
    PlaySession out;
    out.client_session_id = o->id("client_session_id");
    out.game_id = o->str("game_id", valid_game_key, "game_id");
    out.started_at = o->unix_ms("started_at");
    out.ended_at = o->unix_ms("ended_at");
    o.done();
    return out;
}

json::array ids_value(const std::vector<std::int64_t>& ids) {
    json::array a;
    a.reserve(ids.size());
    for (const std::int64_t id : ids) {
        a.emplace_back(id);
    }
    return a;
}

}  // namespace

ParseResult<PlaySessionsRequest> parse_play_sessions_request(std::string_view body) noexcept {
    return parse_dto<PlaySessionsRequest>(
        body, request_limit(RouteId::uploadPlaySessions), [](const json::value& v) {
            Scope o(v, "", {"sessions"});
            PlaySessionsRequest out;
            out.sessions = o->array("sessions", kMaxPlaySessions, read_play_session);
            if (out.sessions.empty()) {
                invalid("/sessions", "co najmniej jedna sesja");
            }
            o.done();
            return out;
        });
}

ParseResult<PlaySessionsResponse> parse_play_sessions_response(std::string_view body) noexcept {
    return parse_dto<PlaySessionsResponse>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"accepted"});
        PlaySessionsResponse out;
        out.accepted = o->array("accepted", kMaxPlaySessions, read_id);
        o.done();
        return out;
    });
}

std::string to_json(const PlaySessionsRequest& v) {
    json::array a;
    a.reserve(v.sessions.size());
    for (const PlaySession& s : v.sessions) {
        a.emplace_back(json::object{{"client_session_id", s.client_session_id},
                                    {"game_id", s.game_id},
                                    {"started_at", s.started_at},
                                    {"ended_at", s.ended_at}});
    }
    return dump(json::object{{"sessions", std::move(a)}});
}

std::string to_json(const PlaySessionsResponse& v) {
    return dump(json::object{{"accepted", ids_value(v.accepted)}});
}

namespace {

bool valid_media_ref(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 256 && std::ranges::all_of(s, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
               c == '_' || c == '/' || c == '-';
    });
}

MediaPlanSource read_plan_source(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"type", "ref"});
    MediaPlanSource out;
    out.type = o->enum_of<MediaFetchSource>("type");
    out.ref = o->str_opt("ref", valid_media_ref, "ref");
    o.done();
    return out;
}

MediaPlanItem read_plan_item(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"game_id", "kind", "sha256", "variant", "sources"});
    MediaPlanItem out;
    out.game_id = o->str("game_id", valid_game_key, "game_id");
    out.kind = o->enum_of<MediaKind>("kind");
    out.sha256 = o->str("sha256", valid_sha256, "sha256");
    out.variant = o->enum_of<MediaVariant>("variant");
    out.sources = o->array("sources", 4, read_plan_source);
    if (out.sources.empty() || out.sources.front().type != MediaFetchSource::server) {
        invalid(ptr + "/sources", "pierwsze źródło to server");
    }
    o.done();
    return out;
}

DeviceMediaItem read_device_media(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"game_id", "kind", "sha256", "source"});
    DeviceMediaItem out;
    out.game_id = o->str("game_id", valid_game_key, "game_id");
    out.kind = o->enum_of<MediaKind>("kind");
    out.sha256 = o->str("sha256", valid_sha256, "sha256");
    out.source = o->enum_of<MediaFetchSource>("source");
    o.done();
    return out;
}

bool valid_art_target(std::string_view s) noexcept {
    return s.starts_with("sys:") ? valid_system_id(s.substr(4)) : valid_game_key(s);
}

ArtChoice read_art_choice(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"target", "kind", "animated", "provider", "ref", "manual"});
    ArtChoice out;
    out.target = o->str("target", valid_art_target, "target");
    out.kind = o->enum_of<MediaKind>("kind");
    if (out.kind != MediaKind::cover && out.kind != MediaKind::hero && out.kind != MediaKind::logo) {
        invalid(ptr + "/kind", "dozwolone: cover, hero, logo");
    }
    out.animated = o->boolean("animated");
    out.provider = o->enum_opt<ArtProvider>("provider");
    const auto ref = o->str_opt("ref", valid_art_ref, "ref");
    if (ref.has_value() != out.provider.has_value()) {
        invalid(ptr + "/ref", "provider i ref występują razem");
    }
    out.ref = ref.value_or("");
    out.manual = o->boolean("manual");
    o.done();
    return out;
}

json::array art_choices_value(const std::vector<ArtChoice>& items) {
    json::array out;
    out.reserve(items.size());
    for (const ArtChoice& i : items) {
        json::object o{{"target", i.target},
                       {"kind", to_string(i.kind)},
                       {"animated", i.animated},
                       {"manual", i.manual}};
        if (i.provider) {
            o["provider"] = to_string(*i.provider);
            o["ref"] = i.ref;
        }
        out.emplace_back(std::move(o));
    }
    return out;
}

}  // namespace

bool valid_art_ref(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 512 && !s.starts_with('/') && s.find("..") == std::string_view::npos &&
           std::ranges::none_of(s, [](char c) {
               const auto u = static_cast<unsigned char>(c);
               return u < 0x20U || u == 0x7FU || c == '\\' || c == '?' || c == '#' || c == '%' || c == ':';
           });
}

bool valid_series_name(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 400 && valid_display_text(s);
}

bool valid_series_art_name(std::string_view s) noexcept {
    return s.size() <= kMaxSeriesArtName && valid_series_name(s) &&
           s.find_first_of("\"\\") == std::string_view::npos;
}

// Bajty: pełna strona (500 wpisów, ucieczki JSON podwajają) mieści się w kMaxResponseBody.
bool valid_series_entry(const GameSeries& v) noexcept {
    std::size_t bytes = v.target.size();
    const bool is_series = v.target.starts_with(kSeriesTarget);
    if (is_series && !v.groups.empty()) {
        return false;
    }
    if (v.series) {
        for (const std::string& s : *v.series) {
            bytes += s.size();
            if (is_series && v.target.compare(kSeriesTarget.size(), std::string::npos, s) == 0) {
                return false;
            }
        }
    }
    for (const std::string& s : v.groups) {
        bytes += s.size();
    }
    return bytes <= kMaxSeriesBytes;
}

namespace {

bool valid_series_target(std::string_view s) noexcept {
    return s.starts_with(kSeriesTarget) ? valid_series_name(s.substr(kSeriesTarget.size()))
                                        : valid_game_key(s);
}

json::array names_value(const std::vector<std::string>& names) {
    json::array out;
    for (const std::string& n : names) {
        out.emplace_back(n);
    }
    return out;
}

GameSeries read_game_series(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"target", "series", "groups", "order", "manual"});
    GameSeries out;
    out.target = o->str("target", valid_series_target, "target");
    if (const json::value* names = o->find("series"); names != nullptr) {
        out.series =
            read_unique_strings(*names, child_pointer(ptr, "series"), kMaxSeriesNames, valid_series_name);
    }
    out.groups = read_unique_strings(o->child("groups"), child_pointer(ptr, "groups"), kMaxSeriesNames,
                                     valid_series_name);
    out.order = o->release_s("order");
    out.manual = o->boolean("manual");
    o.done();
    if (!valid_series_entry(out)) {
        invalid(ptr, "za długie nazwy albo seria nadrzędna samej siebie");
    }
    return out;
}

json::array game_series_value(const std::vector<GameSeries>& items) {
    json::array out;
    out.reserve(items.size());
    for (const GameSeries& i : items) {
        json::object o{{"target", i.target},
                       {"groups", names_value(i.groups)},
                       {"order", i.order},
                       {"manual", i.manual}};
        if (i.series) {
            o["series"] = names_value(*i.series);
        }
        out.emplace_back(std::move(o));
    }
    return out;
}

}  // namespace

ParseResult<GameSeriesPage> parse_game_series_page(std::string_view body) noexcept {
    return parse_dto<GameSeriesPage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "rev", "more"});
        GameSeriesPage out;
        out.items = o->array("items", kMaxSeriesPage, read_game_series);
        out.rev = o->unix_ms("rev");
        out.more = o->boolean("more");
        o.done();
        return out;
    });
}

ParseResult<GameSeriesReport> parse_game_series_report(std::string_view body) noexcept {
    return parse_dto<GameSeriesReport>(body, request_limit(RouteId::putSeries), [](const json::value& v) {
        Scope o(v, "", {"items"});
        GameSeriesReport out;
        out.items = o->array("items", kMaxSeriesReport, read_game_series);
        if (out.items.empty()) {
            invalid("/items", "co najmniej jedna pozycja");
        }
        o.done();
        return out;
    });
}

std::string to_json(const GameSeriesPage& v) {
    return dump(json::object{{"items", game_series_value(v.items)}, {"rev", v.rev}, {"more", v.more}});
}

std::string to_json(const GameSeriesReport& v) {
    return dump(json::object{{"items", game_series_value(v.items)}});
}

ParseResult<DescriptionQuery> parse_description_query(std::string_view body) noexcept {
    return parse_dto<DescriptionQuery>(body, request_limit(RouteId::findDescription),
                                       [](const json::value& v) {
                                           Scope o(v, "", {"query"});
                                           DescriptionQuery out{o->str("query", valid_display_text, "query")};
                                           o.done();
                                           return out;
                                       });
}

std::string to_json(const DescriptionQuery& v) {
    return dump(json::object{{"query", v.query}});
}

ParseResult<DescriptionCandidates> parse_description_candidates(std::string_view body) noexcept {
    return parse_dto<DescriptionCandidates>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"title", "manual", "items"});
        DescriptionCandidates out;
        out.title = o->str("title", valid_title, "title");
        out.manual = o->boolean("manual");
        out.items =
            o->array("items", kMaxDescriptionCandidates, [](const json::value& e, const std::string& p) {
                Scope i(e, p, {"id", "title", "year"});
                DescriptionCandidate one;
                one.id = i->id("id");
                one.title = i->str("title", valid_title, "title");
                one.year = i->small_int_opt("year", 1950, 2100);
                i.done();
                return one;
            });
        o.done();
        return out;
    });
}

std::string to_json(const DescriptionCandidates& v) {
    json::array items;
    for (const DescriptionCandidate& c : v.items) {
        json::object o{{"id", c.id}, {"title", c.title}};
        if (c.year) {
            o["year"] = *c.year;
        }
        items.push_back(std::move(o));
    }
    return dump(json::object{{"title", v.title}, {"manual", v.manual}, {"items", std::move(items)}});
}

ParseResult<DescriptionMatch> parse_description_match(std::string_view body) noexcept {
    return parse_dto<DescriptionMatch>(body, request_limit(RouteId::setDescriptionMatch),
                                       [](const json::value& v) {
                                           Scope o(v, "", {"title", "id"});
                                           DescriptionMatch out;
                                           out.title = o->str("title", valid_display_text, "title");
                                           out.id = o->id_opt("id");
                                           if (out.title.empty() && out.id) {
                                               invalid("/title", "pozycja z listy bez nazwy");
                                           }
                                           o.done();
                                           return out;
                                       });
}

std::string to_json(const DescriptionMatch& v) {
    json::object o{{"title", v.title}};
    if (v.id) {
        o["id"] = *v.id;
    }
    return dump(o);
}

ParseResult<ReleaseFix> parse_release_fix(std::string_view body) noexcept {
    return parse_dto<ReleaseFix>(body, request_limit(RouteId::setReleaseFix), [](const json::value& v) {
        Scope o(v, "", {"automatic", "main"});
        ReleaseFix out;
        out.automatic = o->boolean("automatic");
        out.main = o->str_opt("main", valid_game_key, "main");
        if (out.automatic && out.main) {
            invalid("/main", "gra docelowa przy łączeniu automatycznym");
        }
        o.done();
        return out;
    });
}

std::string to_json(const ReleaseFix& v) {
    json::object o{{"automatic", v.automatic}};
    if (v.main) {
        o["main"] = *v.main;
    }
    return dump(o);
}

ParseResult<SeriesLookup> parse_series_lookup(std::string_view body) noexcept {
    return parse_dto<SeriesLookup>(body, request_limit(RouteId::lookupSeries), [](const json::value& v) {
        Scope o(v, "", {"games"});
        SeriesLookup out;
        out.games = o->array("games", kMaxSeriesReport, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr, {"game", "title"});
            SeriesLookup::Game one;
            one.game = g->str(
                "game",
                [](std::string_view s) noexcept { return s.starts_with("steam:") && valid_game_key(s); },
                "gra ze Steama");
            one.title = g->str("title", valid_title, "title");
            g.done();
            return one;
        });
        if (out.games.empty()) {
            invalid("/games", "co najmniej jedna pozycja");
        }
        o.done();
        return out;
    });
}

std::string to_json(const SeriesLookup& v) {
    json::array games;
    games.reserve(v.games.size());
    for (const SeriesLookup::Game& g : v.games) {
        games.push_back(json::object{{"game", g.game}, {"title", g.title}});
    }
    return dump(json::object{{"games", std::move(games)}});
}

ParseResult<SeriesArtList> parse_series_art_list(std::string_view body) noexcept {
    return parse_dto<SeriesArtList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        SeriesArtList out;
        out.items = o->array("items", kMaxSeriesArt, [](const json::value& i, const std::string& ptr) {
            Scope e(i, ptr, {"name", "id"});
            SeriesArtItem item;
            item.name = e->str("name", valid_series_art_name, "name");
            item.id = e->str("id", valid_sha256, "id");
            e.done();
            return item;
        });
        o.done();
        return out;
    });
}

std::string to_json(const SeriesArtList& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const SeriesArtItem& i : v.items) {
        items.emplace_back(json::object{{"name", i.name}, {"id", i.id}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

bool valid_collection_name(std::string_view s) noexcept {
    const auto chars = std::ranges::count_if(s, [](char c) { return (c & 0xC0) != 0x80; });
    return !s.empty() && chars <= 120 && s.front() != ' ' && s.back() != ' ' && valid_display_text(s);
}

namespace {

CollectionEntry read_collection_entry(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"name", "game", "member"});
    CollectionEntry out;
    out.name = o->str("name", valid_collection_name, "name");
    out.game = o->str("game", valid_game_key, "game");
    out.member = o->boolean("member");
    o.done();
    return out;
}

json::array collection_value(const std::vector<CollectionEntry>& items) {
    json::array out;
    out.reserve(items.size());
    for (const CollectionEntry& i : items) {
        out.emplace_back(json::object{{"name", i.name}, {"game", i.game}, {"member", i.member}});
    }
    return out;
}

}  // namespace

ParseResult<CollectionPage> parse_collection_page(std::string_view body) noexcept {
    return parse_dto<CollectionPage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "rev", "more"});
        CollectionPage out;
        out.items = o->array("items", kMaxCollectionPage, read_collection_entry);
        out.rev = o->unix_ms("rev");
        out.more = o->boolean("more");
        o.done();
        return out;
    });
}

ParseResult<CollectionReport> parse_collection_report(std::string_view body) noexcept {
    return parse_dto<CollectionReport>(
        body, request_limit(RouteId::putCollections), [](const json::value& v) {
            Scope o(v, "", {"items"});
            CollectionReport out;
            out.items = o->array("items", kMaxCollectionReport, read_collection_entry);
            if (out.items.empty()) {
                invalid("/items", "co najmniej jedna pozycja");
            }
            o.done();
            return out;
        });
}

std::string to_json(const CollectionPage& v) {
    return dump(json::object{{"items", collection_value(v.items)}, {"rev", v.rev}, {"more", v.more}});
}

std::string to_json(const CollectionReport& v) {
    return dump(json::object{{"items", collection_value(v.items)}});
}

namespace {

bool valid_account_key(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 64 && std::ranges::all_of(s, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    });
}

bool valid_account_value(std::string_view s) noexcept {
    return s.size() <= kMaxAccountSettingValue && no_controls(s);
}

}  // namespace

bool valid_account_setting(const AccountSetting& s) noexcept {
    return valid_account_key(s.key) && valid_account_value(s.value);
}

ParseResult<AccountSettings> parse_account_settings(std::string_view body) noexcept {
    return parse_dto<AccountSettings>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        AccountSettings out;
        out.items = o->array("items", kMaxAccountSettings, [](const json::value& i, const std::string& ptr) {
            Scope e(i, ptr, {"key", "value"});
            AccountSetting s;
            s.key = e->str("key", valid_account_key, "key");
            s.value = e->str("value", valid_account_value, "value");
            e.done();
            return s;
        });
        o.done();
        return out;
    });
}

std::string to_json(const AccountSettings& v) {
    json::array items;
    for (const AccountSetting& s : v.items) {
        items.emplace_back(json::object{{"key", s.key}, {"value", s.value}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

namespace {

template <std::size_t N>
bool valid_vault_bytes(std::string_view s) noexcept {
    return s.size() == N && all_of_chars(s, is_base64url);
}

bool valid_vault_data(std::string_view s) noexcept {
    return !s.empty() && s.size() <= kMaxVaultData && all_of_chars(s, is_base64url);
}

VaultBox read_vault_box(const json::value& v, const std::string& ptr,
                        bool (*valid)(std::string_view) noexcept) {
    Scope o(v, ptr, {"nonce", "ciphertext", "tag"});
    VaultBox out;
    out.nonce = o->str("nonce", valid_vault_bytes<16>, "nonce");
    out.ciphertext = o->str("ciphertext", valid, "ciphertext");
    out.tag = o->str("tag", valid_vault_bytes<22>, "tag");
    o.done();
    return out;
}

SecretVault read_secret_vault(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"format_version", "vault_id", "revision", "kdf", "wrapped_dek", "payload"});
    SecretVault out;
    static_cast<void>(o->small_int("format_version", 1, 1));
    out.vault_id = o->str("vault_id", valid_server_id, "vault_id");
    out.revision = o->id("revision");
    Scope kdf(o->child("kdf"), ptr + "/kdf", {"name", "salt", "memory_kib", "iterations", "parallelism"});
    static_cast<void>(
        kdf->str("name", [](std::string_view s) noexcept { return s == "argon2id"; }, "argon2id"));
    out.salt = kdf->str("salt", valid_vault_bytes<22>, "salt");
    out.memory_kib = kdf->small_int("memory_kib", 65536, 262144);
    out.iterations = kdf->small_int("iterations", 3, 10);
    out.parallelism = kdf->small_int("parallelism", 1, 8);
    kdf.done();
    out.wrapped_dek = read_vault_box(o->child("wrapped_dek"), ptr + "/wrapped_dek", valid_vault_bytes<43>);
    out.payload = read_vault_box(o->child("payload"), ptr + "/payload", valid_vault_data);
    o.done();
    return out;
}

json::object vault_value(const SecretVault& v) {
    const auto box = [](const VaultBox& b) {
        return json::object{{"nonce", b.nonce}, {"ciphertext", b.ciphertext}, {"tag", b.tag}};
    };
    return json::object{{"format_version", 1},
                        {"vault_id", v.vault_id},
                        {"revision", v.revision},
                        {"kdf", json::object{{"name", "argon2id"},
                                             {"salt", v.salt},
                                             {"memory_kib", v.memory_kib},
                                             {"iterations", v.iterations},
                                             {"parallelism", v.parallelism}}},
                        {"wrapped_dek", box(v.wrapped_dek)},
                        {"payload", box(v.payload)}};
}

}  // namespace

ParseResult<SecretVault> parse_secret_vault(std::string_view body) noexcept {
    return parse_dto<SecretVault>(body, request_limit(RouteId::putSecretVault),
                                  [](const json::value& v) { return read_secret_vault(v, ""); });
}

ParseResult<SecretVaultReset> parse_secret_vault_reset(std::string_view body) noexcept {
    return parse_dto<SecretVaultReset>(body, request_limit(RouteId::resetSecretVault),
                                       [](const json::value& v) {
                                           Scope o(v, "", {"password", "vault_id"});
                                           SecretVaultReset out;
                                           out.password = o->str("password", valid_password, "password");
                                           out.vault_id = o->str("vault_id", valid_server_id, "vault_id");
                                           o.done();
                                           return out;
                                       });
}

std::string to_json(const SecretVault& v) {
    return dump(vault_value(v));
}

std::string to_json(const SecretVaultReset& v) {
    return dump(json::object{{"password", v.password}, {"vault_id", v.vault_id}});
}

ParseResult<VaultKeyRequest> parse_vault_key_request(std::string_view body) noexcept {
    return parse_dto<VaultKeyRequest>(
        body, request_limit(RouteId::requestVaultKey), [](const json::value& v) {
            Scope o(v, "", {"public_key"});
            VaultKeyRequest out;
            out.public_key = o->str("public_key", valid_vault_bytes<43>, "public_key");
            o.done();
            return out;
        });
}

ParseResult<VaultKeyRequestList> parse_vault_key_request_list(std::string_view body) noexcept {
    return parse_dto<VaultKeyRequestList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        VaultKeyRequestList out;
        out.items = o->array("items", 64, [](const json::value& el, const std::string& p) {
            Scope item(el, p, {"device_id", "device_name", "public_key"});
            VaultKeyRequestItem r;
            r.device_id = item->id("device_id");
            r.device_name = item->str("device_name", valid_device_name, "device_name");
            r.public_key = item->str("public_key", valid_vault_bytes<43>, "public_key");
            item.done();
            return r;
        });
        o.done();
        return out;
    });
}

ParseResult<VaultKeyGrant> parse_vault_key_grant(std::string_view body) noexcept {
    return parse_dto<VaultKeyGrant>(body, request_limit(RouteId::grantVaultKey), [](const json::value& v) {
        Scope o(v, "", {"ephemeral_public", "box"});
        VaultKeyGrant out;
        out.ephemeral_public = o->str("ephemeral_public", valid_vault_bytes<43>, "ephemeral_public");
        out.box = read_vault_box(o->child("box"), "/box", valid_vault_bytes<43>);
        o.done();
        return out;
    });
}

std::string to_json(const VaultKeyRequest& v) {
    return dump(json::object{{"public_key", v.public_key}});
}

std::string to_json(const VaultKeyRequestList& v) {
    json::array arr;
    arr.reserve(v.items.size());
    for (const VaultKeyRequestItem& r : v.items) {
        arr.push_back(json::object{
            {"device_id", r.device_id}, {"device_name", r.device_name}, {"public_key", r.public_key}});
    }
    return dump(json::object{{"items", std::move(arr)}});
}

std::string to_json(const VaultKeyGrant& v) {
    return dump(json::object{
        {"ephemeral_public", v.ephemeral_public},
        {"box", json::object{{"nonce", v.box.nonce}, {"ciphertext", v.box.ciphertext}, {"tag", v.box.tag}}}});
}

ParseResult<ArtChoicePage> parse_art_choice_page(std::string_view body) noexcept {
    return parse_dto<ArtChoicePage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "rev", "more"});
        ArtChoicePage out;
        out.items = o->array("items", kMaxArtChoices, read_art_choice);
        out.rev = o->unix_ms("rev");
        out.more = o->boolean("more");
        o.done();
        return out;
    });
}

ParseResult<ArtChoiceReport> parse_art_choice_report(std::string_view body) noexcept {
    return parse_dto<ArtChoiceReport>(body, request_limit(RouteId::putArtChoices), [](const json::value& v) {
        Scope o(v, "", {"items"});
        ArtChoiceReport out;
        out.items = o->array("items", kMaxArtChoiceReport, read_art_choice);
        if (out.items.empty()) {
            invalid("/items", "co najmniej jedna pozycja");
        }
        o.done();
        return out;
    });
}

std::string to_json(const ArtChoicePage& v) {
    return dump(json::object{{"items", art_choices_value(v.items)}, {"rev", v.rev}, {"more", v.more}});
}

std::string to_json(const ArtChoiceReport& v) {
    return dump(json::object{{"items", art_choices_value(v.items)}});
}

ParseResult<MediaPlanPage> parse_media_plan_page(std::string_view body) noexcept {
    return parse_dto<MediaPlanPage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "next_cursor"});
        MediaPlanPage out;
        out.items = o->array("items", kMaxMediaPlanItems, read_plan_item);
        o->require_present("next_cursor");
        out.next_cursor = o->str_opt("next_cursor", valid_cursor, "next_cursor");
        o.done();
        return out;
    });
}

ParseResult<DeviceMediaReport> parse_device_media_report(std::string_view body) noexcept {
    return parse_dto<DeviceMediaReport>(
        body, request_limit(RouteId::reportDeviceMedia), [](const json::value& v) {
            Scope o(v, "", {"items"});
            DeviceMediaReport out;
            out.items = o->array("items", kMaxDeviceMediaItems, read_device_media);
            if (out.items.empty()) {
                invalid("/items", "co najmniej jedna pozycja");
            }
            o.done();
            return out;
        });
}

std::string to_json(const MediaPlanPage& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const MediaPlanItem& i : v.items) {
        json::array sources;
        for (const MediaPlanSource& s : i.sources) {
            json::object so{{"type", to_string(s.type)}};
            if (s.ref) {
                so["ref"] = *s.ref;
            }
            sources.emplace_back(std::move(so));
        }
        items.emplace_back(json::object{{"game_id", i.game_id},
                                        {"kind", to_string(i.kind)},
                                        {"sha256", i.sha256},
                                        {"variant", to_string(i.variant)},
                                        {"sources", std::move(sources)}});
    }
    return dump(
        json::object{{"items", std::move(items)},
                     {"next_cursor", v.next_cursor ? json::value(*v.next_cursor) : json::value(nullptr)}});
}

std::string to_json(const DeviceMediaReport& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const DeviceMediaItem& i : v.items) {
        items.emplace_back(json::object{{"game_id", i.game_id},
                                        {"kind", to_string(i.kind)},
                                        {"sha256", i.sha256},
                                        {"source", to_string(i.source)}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

// ================================================================================================ parsery
bool is_media_mime(std::string_view s) noexcept {
    return s == "image/webp" || s == "image/png" || s == "image/jpeg";
}

ParseResult<std::size_t> parse_media_plan_query(std::string_view query) noexcept {
    if (query.empty()) {
        return kDefaultMediaPlanItems;
    }
    if (!query.starts_with("limit=") || query.find('&') != std::string_view::npos) {
        return query_error(ErrorCode::bad_request, "", "dozwolony jest tylko parametr limit");
    }
    const auto n = query_int(query.substr(6));
    if (!n || *n < 1 || *n > static_cast<std::int64_t>(kMaxMediaPlanItems)) {
        return query_error(ErrorCode::validation_failed, "/limit", "liczba poza zakresem 1–5000");
    }
    return static_cast<std::size_t>(*n);
}

ParseResult<std::int64_t> parse_since_query(std::string_view query) noexcept {
    if (query.empty()) {
        return 0;
    }
    if (!query.starts_with("since=") || query.find('&') != std::string_view::npos) {
        return query_error(ErrorCode::bad_request, "", "dozwolony jest tylko parametr since");
    }
    const auto n = query_int(query.substr(6));
    if (!n || *n < 0) {
        return query_error(ErrorCode::validation_failed, "/since", "oczekiwano liczby od 0");
    }
    return *n;
}

ParseResult<MediaVariant> parse_media_query(std::string_view query) noexcept {
    if (query.empty()) {
        return MediaVariant::orig;
    }
    if (!query.starts_with("v=") || query.find('&') != std::string_view::npos) {
        return query_error(ErrorCode::bad_request, "", "dozwolony jest tylko parametr v");
    }
    const auto variant = parse<MediaVariant>(query.substr(2));
    if (!variant) {
        return query_error(ErrorCode::validation_failed, "/v", "nieznany wariant");
    }
    return *variant;
}

bool is_language_tag(std::string_view s) noexcept {
    return valid_language_tag(s);
}

bool valid_cursor(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 256 && all_of_chars(s, is_base64url);
}

ParseResult<LibraryQuery> parse_library_query(std::string_view query) noexcept {
    LibraryQuery out;
    bool seen_since = false;
    bool seen_cursor = false;
    bool seen_limit = false;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == pair.size()) {
            return query_error(ErrorCode::bad_request, "", "niepoprawny parametr zapytania");
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value = pair.substr(eq + 1);
        bool* seen = nullptr;
        if (key == "since") {
            seen = &seen_since;
        } else if (key == "cursor") {
            seen = &seen_cursor;
        } else if (key == "limit") {
            seen = &seen_limit;
        }
        if (seen == nullptr) {
            return query_error(ErrorCode::bad_request, "", "nieznany parametr zapytania");
        }
        if (*seen) {
            return query_error(ErrorCode::bad_request, "/" + std::string(key), "powtórzony parametr");
        }
        *seen = true;
        if (key == "cursor") {
            if (!valid_cursor(value)) {
                return query_error(ErrorCode::validation_failed, "/cursor", "niepoprawny kursor");
            }
            out.cursor = std::string(value);
            continue;
        }
        const auto n = query_int(value);
        if (key == "since") {
            if (!n || *n > kMaxId) {
                return query_error(ErrorCode::validation_failed, "/since", "liczba poza zakresem");
            }
            out.since = *n;
        } else {
            if (!n || *n < 1 || *n > static_cast<std::int64_t>(kMaxLibraryPageItems)) {
                return query_error(ErrorCode::validation_failed, "/limit", "liczba poza zakresem");
            }
            out.limit = static_cast<std::size_t>(*n);
        }
    }
    if (out.since && out.cursor) {
        return query_error(ErrorCode::bad_request, "", "since i cursor wykluczają się");
    }
    return out;
}

ParseResult<EnrollRequest> parse_enroll_request(std::string_view body) noexcept {
    return parse_dto<EnrollRequest>(body, request_limit(RouteId::enrollDevice), [](const json::value& v) {
        Scope o(v, "", {"login", "password", "device_name", "enroll_code"});
        EnrollRequest out;
        out.enroll_code = o->str_opt("enroll_code", valid_enroll_code, "kod rejestracji");
        // Z kodem login i hasło można pominąć, ale tylko razem.
        if (!out.enroll_code || o->present("login") || o->present("password")) {
            out.login = o->str("login", valid_login, "login");
            out.password = o->str("password", valid_password, "hasło");
        }
        out.device_name = o->str("device_name", valid_device_name, "nazwa urządzenia");
        o.done();
        return out;
    });
}

ParseResult<EnrollPollRequest> parse_enroll_poll_request(std::string_view body) noexcept {
    return parse_dto<EnrollPollRequest>(
        body, request_limit(RouteId::pollEnrollment), [](const json::value& v) {
            Scope o(v, "", {"enroll_id", "poll_secret"});
            EnrollPollRequest out;
            out.enroll_id = o->id("enroll_id");
            out.poll_secret = o->str("poll_secret", valid_poll_secret, "poll_secret");
            o.done();
            return out;
        });
}

ParseResult<TokenRequest> parse_token_request(std::string_view body) noexcept {
    return parse_dto<TokenRequest>(body, request_limit(RouteId::issueAccessToken), [](const json::value& v) {
        Scope o(v, "", {"device_token"});
        TokenRequest out;
        out.device_token = o->str("device_token", valid_device_token, "device_token");
        o.done();
        return out;
    });
}

ParseResult<EnrollDecision> parse_enroll_decision(std::string_view body) noexcept {
    return parse_dto<EnrollDecision>(body, request_limit(RouteId::decidePendingDevice),
                                     [](const json::value& v) {
                                         Scope o(v, "", {"allow"});
                                         EnrollDecision out;
                                         out.allow = o->boolean("allow");
                                         o.done();
                                         return out;
                                     });
}

ParseResult<ServerInfo> parse_server_info(std::string_view body) noexcept {
    return parse_dto<ServerInfo>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"server_id", "name", "version", "api", "zone", "features", "spki_sha256", "server_time"});
        ServerInfo out;
        out.server_id = o->str("server_id", valid_server_id, "server_id");
        out.name = o->str_opt("name", valid_display_text, "name");
        out.version = o->str_opt("version", valid_semver, "version");
        out.api = o->small_int("api", kApiVersion, kApiVersion);
        out.zone = o->enum_of<NetworkZone>("zone");
        out.features =
            o->array_opt("features", kMaxFeatures, [](const json::value& e, const std::string& ptr) {
                if (!e.is_string()) {
                    invalid(ptr, "oczekiwano napisu");
                }
                const auto f = parse<ServerFeature>(std::string_view{e.get_string()});
                if (!f) {
                    invalid(ptr, "nieznana wartość wyliczenia");
                }
                return *f;
            });
        if (out.features) {
            auto sorted = *out.features;
            std::ranges::sort(sorted);
            if (std::ranges::adjacent_find(sorted) != sorted.end()) {
                invalid("/features", "powtórzone elementy");
            }
        }
        out.spki_sha256 = o->str_opt("spki_sha256", valid_sha256, "spki_sha256");
        out.server_time = o->unix_ms("server_time");
        o.done();
        return out;
    });
}

ParseResult<EnrollResponse> parse_enroll_response(std::string_view body) noexcept {
    return parse_dto<EnrollResponse>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"state", "server_id", "enroll_id", "poll_secret", "poll_interval_s", "expires_at",
                 "device_id", "device_token", "vault_transfer"});
        EnrollResponse out;
        out.state = o->enum_of<EnrollState>("state");
        out.server_id = o->str("server_id", valid_server_id, "server_id");
        out.enroll_id = o->id_opt("enroll_id");
        out.poll_secret = o->str_opt("poll_secret", valid_poll_secret, "poll_secret");
        out.poll_interval_s = o->small_int_opt("poll_interval_s", 5, 60);
        out.expires_at = o->unix_ms_opt("expires_at");
        out.device_id = o->id_opt("device_id");
        out.device_token = o->str_opt("device_token", valid_device_token, "device_token");
        if (const json::value* vt = o->find("vault_transfer")) {
            out.vault_transfer = read_vault_box(*vt, "/vault_transfer", valid_vault_bytes<43>);
        }
        o.done();
        // Urządzenie i jego token istnieją tylko po zatwierdzeniu.
        if (out.state != EnrollState::approved && (out.device_token || out.device_id || out.vault_transfer)) {
            invalid(out.device_token ? "/device_token"
                    : out.device_id  ? "/device_id"
                                     : "/vault_transfer",
                    "tylko dla state = approved");
        }
        return out;
    });
}

ParseResult<TokenResponse> parse_token_response(std::string_view body) noexcept {
    return parse_dto<TokenResponse>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"access_token", "token_type", "zone", "expires_in", "expires_at", "device_id", "user"});
        TokenResponse out;
        out.access_token = o->str("access_token", valid_access_token, "access_token");
        const auto only_bearer = +[](std::string_view s) noexcept { return s == "Bearer"; };
        (void)o->str("token_type", only_bearer, "token_type");
        out.zone = o->enum_of<NetworkZone>("zone");
        (void)o->small_int("expires_in", kTokenExpiresInS, kTokenExpiresInS);
        out.expires_at = o->unix_ms("expires_at");
        out.device_id = o->id("device_id");
        out.user = read_user_self(o->child("user"), "/user");
        o.done();
        return out;
    });
}

ParseResult<DeviceList> parse_device_list(std::string_view body) noexcept {
    return parse_dto<DeviceList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        DeviceList out;
        out.items = o->array("items", kMaxDevices, read_device);
        o.done();
        return out;
    });
}

ParseResult<EnrollRequestList> parse_enroll_request_list(std::string_view body) noexcept {
    return parse_dto<EnrollRequestList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        EnrollRequestList out;
        out.items = o->array("items", kMaxEnrollRequests, read_enroll_request_info);
        o.done();
        return out;
    });
}

ParseResult<ReleasePage> parse_release_page(std::string_view body) noexcept {
    return parse_dto<ReleasePage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "rev", "more"});
        ReleasePage out;
        out.items = o->array("items", kMaxReleasePage, [](const json::value& item, const std::string& ptr) {
            Scope i(item, ptr, {"id", "main", "title"});
            GameRelease r;
            r.id = i->str("id", valid_game_key, "id");
            r.main = i->str("main", valid_game_key, "main");
            r.title = i->str("title", valid_title, "title");
            i.done();
            return r;
        });
        out.rev = o->unix_ms("rev");
        out.more = o->boolean("more");
        o.done();
        return out;
    });
}

ParseResult<LibraryPage> parse_library_page(std::string_view body) noexcept {
    return parse_dto<LibraryPage>(body, kMaxLibraryPageBody, [](const json::value& v) {
        Scope o(v, "", {"rev", "server_rev", "reset", "upserts", "deletes", "next_cursor"});
        LibraryPage out;
        out.rev = o->unix_ms("rev");
        out.server_rev = o->unix_ms("server_rev");
        out.reset = o->boolean("reset");
        out.upserts = o->array("upserts", kMaxLibraryPageItems, read_library_item);
        out.deletes = o->array("deletes", kMaxLibraryPageItems, read_game_key);
        o->require_present("next_cursor");
        out.next_cursor = o->str_opt("next_cursor", valid_cursor, "next_cursor");
        o.done();
        return out;
    });
}

ParseResult<std::vector<DescriptionBlock>> parse_description_blocks(std::string_view body) noexcept {
    return parse_dto<std::vector<DescriptionBlock>>(body, kMaxResponseBody,
                                                    [](const json::value& v) { return read_blocks(v, ""); });
}

namespace {

bool valid_rom_region(std::string_view s) noexcept {
    const auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    return s.size() >= 2 && s.size() <= 32 && alpha(s.front()) &&
           std::ranges::all_of(s, [&](char c) { return alpha(c) || c == ' '; });
}

bool valid_rom_package(std::string_view s) noexcept {
    return valid_package_id(PackageKind::rom, s);
}

RomVariant read_rom_variant(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr,
            {"id", "package", "name", "regions", "languages", "revision", "tags", "translation", "serial",
             "discs", "size", "verified", "hidden", "is_default", "system_id"});
    RomVariant out;
    out.id = o->id("id");
    out.package = o->str("package", valid_rom_package, "id pakietu");
    out.name = o->str("name", valid_title, "name");
    out.regions =
        read_unique_strings(o->child("regions"), child_pointer(ptr, "regions"), 16, valid_rom_region);
    out.languages =
        read_unique_strings(o->child("languages"), child_pointer(ptr, "languages"), 32, valid_language_tag);
    out.tags = o->array("tags", 12, [](const json::value& e, const std::string& p) {
        const auto tag =
            e.is_string() ? parse<RomVariantTag>(std::string_view{e.get_string()}) : std::nullopt;
        if (!tag) {
            invalid(p, "nieznana wartość wyliczenia");
        }
        return *tag;
    });
    if (const json::value* t = o->find("translation")) {
        Scope s(*t, child_pointer(ptr, "translation"), {"lang"});
        out.translation_lang = s->str("lang", valid_language_tag, "lang");
        s.done();
    }
    out.discs = o->small_int("discs", 1, 16);
    out.size = o->unix_ms("size");  // liczba bajtów ≥ 0 w zakresie id
    out.verified = o->find("verified") != nullptr && o->boolean_value("verified");
    out.hidden = o->boolean("hidden");
    out.is_default = o->boolean("is_default");
    out.system_id = o->str_opt("system_id", valid_system_id, "system_id");
    o.done();
    return out;
}

json::array variants_value(const std::vector<RomVariant>& items) {
    json::array out;
    for (const RomVariant& v : items) {
        json::array tags;
        for (const RomVariantTag t : v.tags) {
            tags.emplace_back(to_string(t));
        }
        json::object o{{"id", v.id},
                       {"package", v.package},
                       {"name", v.name},
                       {"regions", strings_value(v.regions)},
                       {"languages", strings_value(v.languages)},
                       {"tags", std::move(tags)},
                       {"discs", v.discs},
                       {"size", v.size},
                       {"verified", v.verified},
                       {"hidden", v.hidden},
                       {"is_default", v.is_default}};
        if (v.translation_lang) {
            o["translation"] = json::object{{"lang", *v.translation_lang}};
        }
        if (v.system_id) {
            o["system_id"] = *v.system_id;
        }
        out.push_back(std::move(o));
    }
    return out;
}

bool valid_any_package(std::string_view s) noexcept {
    return package_kind_of(s).has_value();
}
bool lower_word(std::string_view s, std::size_t max) noexcept {
    return !s.empty() && s.size() <= max && std::ranges::all_of(s, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}
bool valid_word32(std::string_view s) noexcept {
    return lower_word(s, 32);
}
bool valid_word64(std::string_view s) noexcept {
    return lower_word(s, 64);
}
bool valid_setting_name(std::string_view s) noexcept {
    return s.size() <= 64 &&
           all_of_chars(s, [](char c) noexcept { return is_alnum(c) || c == '_' || c == '.'; });
}
bool valid_setting_value(std::string_view s) noexcept {
    return s.size() <= 256 && std::ranges::none_of(s, [](char c) {
               return static_cast<unsigned char>(c) < 0x20 || c == '\x7F';
           });
}
// Filtr wstępny `RelPath` z openapi; pełne `safe_rel` sprawdza manifest pakietu.
bool valid_rel_path(std::string_view s) noexcept {
    if (s.empty() || s.size() > 1024 || s.find_first_of("\\<>:\"|?*") != std::string_view::npos ||
        std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == '\x7F'; })) {
        return false;
    }
    while (true) {
        const auto slash = s.find('/');
        const std::string_view part = s.substr(0, slash);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (slash == std::string_view::npos) {
            return true;
        }
        s.remove_prefix(slash + 1);
    }
}

EmulatorChoice read_choice(Obj& o) {
    EmulatorChoice out;
    out.emulator = o.str("emulator", valid_word32, "emulator");
    out.core = o.str_opt("core", valid_word64, "core");
    out.channel = o.enum_of<ReleaseChannel>("channel");
    return out;
}

json::object choice_value(const EmulatorChoice& c) {
    return {{"emulator", c.emulator},
            {"core", c.core ? json::value(*c.core) : json::value(nullptr)},
            {"channel", to_string(c.channel)}};
}

EmulatorOption read_emulator_option(const json::value& e, const std::string& p) {
    Scope s(e, p, {"emulator", "core", "channel", "display", "is_default"});
    EmulatorOption x;
    x.choice = read_choice(*s);
    x.display = s->str("display", valid_display_text, "display");
    x.is_default = s->boolean("is_default");
    s.done();
    return x;
}

json::array emulator_options_value(const std::vector<EmulatorOption>& items) {
    json::array out;
    for (const EmulatorOption& x : items) {
        json::object e = choice_value(x.choice);
        e["display"] = x.display;
        e["is_default"] = x.is_default;
        out.push_back(std::move(e));
    }
    return out;
}

std::string read_package(const json::value& e, const std::string& p) {
    if (!e.is_string() || !valid_any_package(std::string_view{e.get_string()})) {
        invalid(p, "niepoprawna wartość: id pakietu");
    }
    return std::string(std::string_view{e.get_string()});
}

LaunchProfile read_launch_profile(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr,
            {"family", "entry", "save_key", "set", "serial", "disc_count", "keyboard", "exts", "settings"});
    LaunchProfile out;
    out.family = o->enum_of<EmulatorFamily>("family");
    out.entry = o->str("entry", valid_rel_path, "entry");
    out.save_key = o->str("save_key", valid_word32, "save_key");
    out.set = o->str_opt("set", valid_word32, "set");
    out.serial = o->str_opt("serial", valid_serial, "serial");
    out.disc_count = o->small_int("disc_count", 1, 16);
    out.keyboard = o->boolean("keyboard");
    out.exts = o->array("exts", 32, [](const json::value& e, const std::string& p) {
        if (!e.is_string() || !valid_word32(std::string_view{e.get_string()})) {
            invalid(p, "niepoprawna wartość: rozszerzenie");
        }
        return std::string(std::string_view{e.get_string()});
    });
    out.settings = o->array("settings", 64, [](const json::value& e, const std::string& p) {
        Scope s(e, p, {"section", "key", "value"});
        EmulatorSetting x;
        x.section = s->str("section", valid_setting_name, "section");
        x.key = s->str("key", valid_setting_name, "key");
        x.value = s->str("value", valid_setting_value, "value");
        s.done();
        return x;
    });
    o.done();
    return out;
}

}  // namespace

ParseResult<EmulatorChoiceRequest> parse_emulator_choice_request(std::string_view body) noexcept {
    return parse_dto<EmulatorChoiceRequest>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"choice"});
        EmulatorChoiceRequest out;
        o->require_present("choice");
        if (const json::value* c = o->find("choice")) {
            Scope s(*c, "/choice", {"emulator", "core", "channel"});
            out.choice = read_choice(*s);
            s.done();
        }
        o.done();
        return out;
    });
}

ParseResult<SystemEmulatorList> parse_system_emulator_list(std::string_view body) noexcept {
    return parse_dto<SystemEmulatorList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        SystemEmulatorList out;
        out.items = o->array("items", 1024, [](const json::value& e, const std::string& p) {
            Scope s(e, p, {"system_id", "title", "choice", "options"});
            SystemEmulators x;
            x.system_id = s->str("system_id", valid_system_id, "system_id");
            x.title = s->str("title", valid_display_text, "title");
            s->require_present("choice");
            if (const json::value* c = s->find("choice")) {
                Scope chosen(*c, child_pointer(p, "choice"), {"emulator", "core", "channel"});
                x.choice = read_choice(*chosen);
                chosen.done();
            }
            x.options = s->array("options", 32, read_emulator_option);
            s.done();
            return x;
        });
        o.done();
        return out;
    });
}

ParseResult<AccountPreferences> parse_account_preferences(std::string_view body) noexcept {
    return parse_dto<AccountPreferences>(
        body, request_limit(RouteId::putMyPreferences), [](const json::value& v) {
            Scope o(v, "",
                    {"rom_regions", "rom_languages", "prefer_translation", "show_hidden_variants", "saved"});
            AccountPreferences out;
            out.rom_regions =
                read_unique_strings(o->child("rom_regions"), "/rom_regions", 16, valid_rom_region);
            out.rom_languages =
                read_unique_strings(o->child("rom_languages"), "/rom_languages", 16, valid_language_tag);
            out.prefer_translation = o->boolean("prefer_translation");
            out.show_hidden_variants = o->boolean("show_hidden_variants");
            out.saved = o->find("saved") != nullptr && o->boolean_value("saved");
            o.done();
            return out;
        });
}

std::string to_json(const AccountPreferences& v) {
    const auto list = [](const std::vector<std::string>& items) {
        json::array a;
        for (const std::string& i : items) {
            a.emplace_back(i);
        }
        return a;
    };
    return dump(json::object{{"rom_regions", list(v.rom_regions)},
                             {"rom_languages", list(v.rom_languages)},
                             {"prefer_translation", v.prefer_translation},
                             {"show_hidden_variants", v.show_hidden_variants},
                             {"saved", v.saved}});
}

ParseResult<RuntimeResolution> parse_runtime_resolution(std::string_view body) noexcept {
    return parse_dto<RuntimeResolution>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"game_id", "system_id", "variant_id", "variant_source", "rom", "emulator", "core", "bios",
                 "choice_source", "launch_profile", "options"});
        RuntimeResolution out;
        out.game_id = o->str("game_id", valid_game_key, "game_id");
        out.system_id = o->str("system_id", valid_system_id, "system_id");
        out.variant_id = o->id("variant_id");
        out.variant_source = o->enum_of<VariantChoiceSource>("variant_source");
        out.rom = o->str("rom", valid_rom_package, "id pakietu");
        out.emulator = o->str("emulator", valid_any_package, "id pakietu");
        o->require_present("core");
        out.core = o->str_opt("core", valid_any_package, "id pakietu");
        out.bios = o->array("bios", 8, read_package);
        out.choice_source = o->enum_of<RuntimeChoiceSource>("choice_source");
        out.launch_profile = read_launch_profile(o->child("launch_profile"), "/launch_profile");
        out.options = o->array("options", 32, read_emulator_option);
        o.done();
        return out;
    });
}

ParseResult<RuntimeSet> parse_runtime_set(std::string_view body) noexcept {
    return parse_dto<RuntimeSet>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        RuntimeSet out;
        out.items = o->array("items", 4096, [](const json::value& e, const std::string& p) {
            Scope s(e, p, {"package", "kind", "index_sha256", "size", "systems", "games"});
            RuntimePackage x;
            x.package = s->str("package", valid_any_package, "id pakietu");
            x.kind = s->enum_of<PackageKind>("kind");
            x.index_sha256 = s->str("index_sha256", valid_sha256, "index_sha256");
            x.size = s->unix_ms("size");  // liczba bajtów ≥ 0 w zakresie id
            x.systems =
                read_unique_strings(s->child("systems"), child_pointer(p, "systems"), 128, valid_system_id);
            x.games = s->unix_ms("games");
            s.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const SystemEmulatorList& v) {
    json::array items;
    for (const SystemEmulators& x : v.items) {
        items.push_back(
            json::object{{"system_id", x.system_id},
                         {"title", x.title},
                         {"choice", x.choice ? json::value(choice_value(*x.choice)) : json::value(nullptr)},
                         {"options", emulator_options_value(x.options)}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

std::string to_json(const EmulatorChoiceRequest& v) {
    return json::serialize(
        json::object{{"choice", v.choice ? json::value(choice_value(*v.choice)) : json::value(nullptr)}});
}

std::string to_json(const RuntimeResolution& v) {
    const auto text_or_null = [](const std::optional<std::string>& s) {
        return s ? json::value(*s) : json::value(nullptr);
    };
    json::array settings;
    for (const EmulatorSetting& s : v.launch_profile.settings) {
        settings.push_back(json::object{{"section", s.section}, {"key", s.key}, {"value", s.value}});
    }
    json::array options = emulator_options_value(v.options);
    return json::serialize(
        json::object{{"game_id", v.game_id},
                     {"system_id", v.system_id},
                     {"variant_id", v.variant_id},
                     {"variant_source", to_string(v.variant_source)},
                     {"rom", v.rom},
                     {"emulator", v.emulator},
                     {"core", text_or_null(v.core)},
                     {"bios", strings_value(v.bios)},
                     {"choice_source", to_string(v.choice_source)},
                     {"launch_profile", json::object{{"family", to_string(v.launch_profile.family)},
                                                     {"entry", v.launch_profile.entry},
                                                     {"save_key", v.launch_profile.save_key},
                                                     {"set", text_or_null(v.launch_profile.set)},
                                                     {"serial", text_or_null(v.launch_profile.serial)},
                                                     {"disc_count", v.launch_profile.disc_count},
                                                     {"keyboard", v.launch_profile.keyboard},
                                                     {"exts", strings_value(v.launch_profile.exts)},
                                                     {"settings", std::move(settings)}}},
                     {"options", std::move(options)}});
}

std::string to_json(const RuntimeSet& v) {
    json::array items;
    for (const RuntimePackage& p : v.items) {
        items.push_back(json::object{{"package", p.package},
                                     {"kind", to_string(p.kind)},
                                     {"index_sha256", p.index_sha256},
                                     {"size", p.size},
                                     {"systems", strings_value(p.systems)},
                                     {"games", p.games}});
    }
    return json::serialize(json::object{{"items", std::move(items)}});
}

ParseResult<GameDetails> parse_game_details(std::string_view body) noexcept {
    return parse_dto<GameDetails>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"id", "source", "system_id", "title", "sort_title", "year", "rev", "ext", "meta",
                 "description", "media", "packages", "languages", "dlcs", "variants", "me"});
        GameDetails out;
        out.id = o->str("id", valid_game_key, "id");
        out.source = o->enum_of<GameSource>("source");
        out.system_id = o->str_opt("system_id", valid_system_id, "system_id");
        out.title = o->str("title", valid_title, "title");
        out.sort_title = o->str("sort_title", valid_title, "sort_title");
        out.year = o->small_int_opt("year", 1950, 2100);
        out.rev = o->id("rev");
        if (const json::value* ext = o->find("ext")) {
            Scope e(*ext, "/ext", {"gog_product_id", "steam_appid"});
            GameExt g;
            g.gog_product_id = e->str_opt("gog_product_id", valid_gog_product_id, "gog_product_id");
            if (const json::value* app = e->find("steam_appid")) {
                if (!app->is_int64() || app->get_int64() < 1 || app->get_int64() > 4294967295LL) {
                    invalid("/ext/steam_appid", "liczba poza zakresem");
                }
                g.steam_appid = app->get_int64();
            }
            e.done();
            out.ext = std::move(g);
        }
        if (const json::value* meta = o->find("meta")) {
            Scope m(*meta, "/meta", {"developer", "publisher", "genres", "release_date", "serial", "discs"});
            GameMeta g;
            g.developer = m->str_opt("developer", valid_display_text, "developer");
            g.publisher = m->str_opt("publisher", valid_display_text, "publisher");
            if (const json::value* genres = m->find("genres")) {
                g.genres = read_unique_strings(*genres, "/meta/genres", 16, valid_genre);
            }
            g.release_date = m->str_opt("release_date", valid_date, "release_date");
            g.serial = m->str_opt("serial", valid_serial, "serial");
            g.discs = m->small_int_opt("discs", 1, 16);
            m.done();
            out.meta = std::move(g);
        }
        if (const json::value* d = o->find("description")) {
            Scope s(*d, "/description", {"blocks", "source", "lang", "ref_state"});
            GameDescription g;
            g.blocks = read_blocks(s->child("blocks"), "/description/blocks");
            g.source = s->enum_of<DescriptionSource>("source");
            g.lang = s->str("lang", valid_language_tag, "lang");
            g.ref_state = s->enum_of<DescriptionRefState>("ref_state");
            s.done();
            out.description = std::move(g);
        }
        out.media = o->array("media", kMaxGameMedia, read_media_ref);
        require_empty_array(*o, "packages");
        require_empty_array(*o, "dlcs");
        out.languages = read_unique_strings(o->child("languages"), "/languages", 64, valid_language_tag);
        auto sorted = out.languages;
        std::ranges::sort(sorted);
        if (std::ranges::adjacent_find(sorted) != sorted.end()) {
            invalid("/languages", "powtórzone elementy");
        }
        if (o->present("variants")) {
            out.variants = o->array("variants", kMaxGameVariants, read_rom_variant);
        }
        if (const json::value* me = o->find("me")) {
            Scope s(*me, "/me", {"variant_id"});
            out.variant_choice = s->id_opt("variant_id");
            s.done();
        }
        o.done();
        return out;
    });
}

ParseResult<Problem> parse_problem(std::string_view body) noexcept {
    return parse_dto<Problem>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"type", "title", "status", "detail", "instance", "code", "errors", "retry_after_s"});
        Problem out;
        out.type = o->str("type", valid_problem_type, "type");
        const auto short_text = +[](std::string_view s) noexcept { return s.size() <= 128; };
        const auto detail_text = +[](std::string_view s) noexcept { return s.size() <= 1024; };
        const auto instance_text = +[](std::string_view s) noexcept { return s.size() <= 64; };
        out.title = o->str("title", short_text, "title");
        out.status = o->small_int("status", 400, 599);
        out.detail = o->str_opt("detail", detail_text, "detail");
        out.instance = o->str_opt("instance", instance_text, "instance");
        out.code = o->enum_of<ErrorCode>("code");
        out.errors = o->array_opt("errors", kMaxProblemErrors, read_problem_error);
        out.retry_after_s = o->small_int_opt("retry_after_s", 1, 86400);
        o.done();
        // Pola muszą się zgadzać tak, jak buduje je make_problem (bad_request może mieć też 415 i 416,
        // limit_exceeded także 431 dla zbyt dużych nagłówków — R3-15).
        const int expected = http_status(out.code);
        const bool status_ok =
            out.status == expected ||
            (out.code == ErrorCode::bad_request && (out.status == 415 || out.status == 416)) ||
            (out.code == ErrorCode::limit_exceeded && out.status == 431);
        if (!status_ok) {
            invalid("/status", "status niezgodny z code");
        }
        if (out.type != "urn:es:problem:" + std::string(to_string(out.code))) {
            invalid("/type", "type niezgodny z code");
        }
        return out;
    });
}

// ================================================================================================
// serializacja
std::string to_json(const ServerInfo& v) {
    json::object o{{"server_id", v.server_id},
                   {"api", v.api},
                   {"zone", std::string(to_string(v.zone))},
                   {"server_time", v.server_time}};
    if (v.name) {
        o["name"] = *v.name;
    }
    if (v.version) {
        o["version"] = *v.version;
    }
    if (v.features) {
        json::array arr;
        for (const ServerFeature f : *v.features) {
            arr.emplace_back(std::string(to_string(f)));
        }
        o["features"] = std::move(arr);
    }
    if (v.spki_sha256) {
        o["spki_sha256"] = *v.spki_sha256;
    }
    return dump(o);
}

std::string to_json(const EnrollRequest& v) {
    json::object o{{"device_name", v.device_name}};
    if (!v.login.empty()) {
        o["login"] = v.login;
    }
    if (!v.password.empty()) {
        o["password"] = v.password;
    }
    if (v.enroll_code) {
        o["enroll_code"] = *v.enroll_code;
    }
    return dump(o);
}

std::string to_json(const EnrollPollRequest& v) {
    return dump(json::object{{"enroll_id", v.enroll_id}, {"poll_secret", v.poll_secret}});
}

std::string to_json(const EnrollResponse& v) {
    json::object o{{"state", std::string(to_string(v.state))}, {"server_id", v.server_id}};
    if (v.enroll_id) {
        o["enroll_id"] = *v.enroll_id;
    }
    if (v.poll_secret) {
        o["poll_secret"] = *v.poll_secret;
    }
    if (v.poll_interval_s) {
        o["poll_interval_s"] = *v.poll_interval_s;
    }
    if (v.expires_at) {
        o["expires_at"] = *v.expires_at;
    }
    if (v.device_id) {
        o["device_id"] = *v.device_id;
    }
    if (v.device_token) {
        o["device_token"] = *v.device_token;
    }
    if (v.vault_transfer) {
        o["vault_transfer"] = json::object{{"nonce", v.vault_transfer->nonce},
                                           {"ciphertext", v.vault_transfer->ciphertext},
                                           {"tag", v.vault_transfer->tag}};
    }
    return dump(o);
}

std::string to_json(const TokenRequest& v) {
    return dump(json::object{{"device_token", v.device_token}});
}

std::string to_json(const TokenResponse& v) {
    return dump(json::object{{"access_token", v.access_token},
                             {"token_type", "Bearer"},
                             {"zone", std::string(to_string(v.zone))},
                             {"expires_in", kTokenExpiresInS},
                             {"expires_at", v.expires_at},
                             {"device_id", v.device_id},
                             {"user", to_value(v.user)}});
}

std::string to_json(const Device& v) {
    return dump(to_value(v));
}

std::string to_json(const DeviceList& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

std::string to_json(const EnrollRequestInfo& v) {
    return dump(to_value(v));
}

std::string to_json(const EnrollRequestList& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

std::string to_json(const EnrollDecision& v) {
    return dump(json::object{{"allow", v.allow}});
}

std::string to_json(const Problem& v) {
    json::object o{
        {"type", v.type}, {"title", v.title}, {"status", v.status}, {"code", std::string(to_string(v.code))}};
    if (v.detail) {
        o["detail"] = *v.detail;
    }
    if (v.instance) {
        o["instance"] = *v.instance;
    }
    if (v.errors) {
        json::array arr;
        for (const ProblemError& e : *v.errors) {
            arr.push_back(json::object{{"pointer", e.pointer}, {"reason", e.reason}});
        }
        o["errors"] = std::move(arr);
    }
    if (v.retry_after_s) {
        o["retry_after_s"] = *v.retry_after_s;
    }
    return dump(o);
}

std::string to_json(const LibraryItem& v) {
    return dump(to_value(v));
}

std::string to_json(const ReleasePage& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const GameRelease& r : v.items) {
        items.emplace_back(json::object{{"id", r.id}, {"main", r.main}, {"title", r.title}});
    }
    return json::serialize(json::object{{"items", std::move(items)}, {"rev", v.rev}, {"more", v.more}});
}

std::string to_json(const LibraryPage& v) {
    json::array deletes;
    deletes.reserve(v.deletes.size());
    for (const std::string& id : v.deletes) {
        deletes.emplace_back(id);
    }
    return dump(
        json::object{{"rev", v.rev},
                     {"server_rev", v.server_rev},
                     {"reset", v.reset},
                     {"upserts", items_of(v.upserts)},
                     {"deletes", std::move(deletes)},
                     {"next_cursor", v.next_cursor ? json::value(*v.next_cursor) : json::value(nullptr)}});
}

std::string to_json(const std::vector<DescriptionBlock>& blocks) {
    return dump(blocks_value(blocks));
}

std::string to_json(const GameDetails& v) {
    json::object o{{"id", v.id},
                   {"source", std::string(to_string(v.source))},
                   {"title", v.title},
                   {"sort_title", v.sort_title},
                   {"rev", v.rev},
                   {"media", media_value(v.media)},
                   {"packages", json::array{}},
                   {"languages", strings_value(v.languages)},
                   {"dlcs", json::array{}}};
    if (v.system_id) {
        o["system_id"] = *v.system_id;
    }
    if (v.year) {
        o["year"] = *v.year;
    }
    if (v.ext) {
        json::object e;
        if (v.ext->gog_product_id) {
            e["gog_product_id"] = *v.ext->gog_product_id;
        }
        if (v.ext->steam_appid) {
            e["steam_appid"] = *v.ext->steam_appid;
        }
        o["ext"] = std::move(e);
    }
    if (v.meta) {
        json::object m;
        if (v.meta->developer) {
            m["developer"] = *v.meta->developer;
        }
        if (v.meta->publisher) {
            m["publisher"] = *v.meta->publisher;
        }
        if (v.meta->genres) {
            m["genres"] = strings_value(*v.meta->genres);
        }
        if (v.meta->release_date) {
            m["release_date"] = *v.meta->release_date;
        }
        if (v.meta->serial) {
            m["serial"] = *v.meta->serial;
        }
        if (v.meta->discs) {
            m["discs"] = *v.meta->discs;
        }
        o["meta"] = std::move(m);
    }
    if (v.description) {
        o["description"] = json::object{{"blocks", blocks_value(v.description->blocks)},
                                        {"source", std::string(to_string(v.description->source))},
                                        {"lang", v.description->lang},
                                        {"ref_state", std::string(to_string(v.description->ref_state))}};
    }
    if (!v.variants.empty()) {
        o["variants"] = variants_value(v.variants);
        o["me"] =
            json::object{{"variant_id", v.variant_choice ? json::value(*v.variant_choice) : json::value()}};
    }
    return dump(o);
}

// ----------------------------------------------------------------------- panel lokalny (admin-local.yaml)
ParseResult<AdminUserCreate> parse_admin_user_create(std::string_view body) noexcept {
    return parse_dto<AdminUserCreate>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"login", "password", "role", "steam_id64"});
        AdminUserCreate out;
        out.login = o->str("login", valid_login, "login");
        out.password = o->str("password", valid_password, "hasło");
        out.role = o->enum_of<UserRole>("role");
        out.steam_id64 = o->str_opt("steam_id64", valid_steam_id64, "steam_id64");
        o.done();
        return out;
    });
}

ParseResult<AdminUserPatch> parse_admin_user_patch(std::string_view body) noexcept {
    return parse_dto<AdminUserPatch>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"role", "password", "steam_id64", "disabled"});
        AdminUserPatch out;
        out.role = o->enum_opt<UserRole>("role");
        out.password = o->str_opt("password", valid_password, "hasło");
        if (o->present("steam_id64")) {
            out.steam_id64 = o->str_opt("steam_id64", valid_steam_id64, "steam_id64");
        }
        if (o->present("disabled")) {
            out.disabled = o->boolean("disabled");
        }
        if (!out.role && !out.password && !out.steam_id64 && !out.disabled) {
            invalid("", "co najmniej jedno pole");
        }
        o.done();
        return out;
    });
}

namespace {

// Kształt adresu IP; poprawność sprawdza konfiguracja serwera (`parse_config`).
bool valid_ip_text(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 64 && std::ranges::all_of(s, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '.' ||
               c == ':';
    });
}

}  // namespace

ParseResult<ServerListen> parse_server_listen(std::string_view body) noexcept {
    return parse_dto<ServerListen>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"address", "port", "local_only", "addresses"});
        ServerListen out;
        out.address = o->str("address", valid_ip_text, "address");
        out.port = o->small_int("port", 1, 65535);
        out.local_only = o->boolean("local_only");
        out.addresses = read_unique_strings(o->child("addresses"), "/addresses", 64, valid_ip_text);
        o.done();
        return out;
    });
}

ParseResult<ServerListenChange> parse_server_listen_change(std::string_view body) noexcept {
    return parse_dto<ServerListenChange>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"address", "port"});
        ServerListenChange out;
        out.address = o->str("address", valid_ip_text, "address");
        out.port = o->small_int("port", 1, 65535);
        o.done();
        return out;
    });
}

ParseResult<ServerUpdate> parse_server_update(std::string_view body) noexcept {
    return parse_dto<ServerUpdate>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"version", "available", "failed"});
        ServerUpdate out;
        out.version = o->str("version", valid_semver, "version");
        o->require_present("available");
        out.available = o->str_opt("available", valid_semver, "version");
        o->require_present("failed");
        out.failed = o->str_opt("failed", valid_semver, "version");
        o.done();
        return out;
    });
}

ParseResult<WebAdminState> parse_web_admin_state(std::string_view body) noexcept {
    return parse_dto<WebAdminState>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"google_ready", "redirect_uri", "invites", "links"});
        WebAdminState out;
        out.google_ready = o->boolean("google_ready");
        out.redirect_uri = o->str("redirect_uri", valid_web_url_or_empty, "redirect_uri");
        out.invites = o->array("invites", kMaxWebRows, read_web_invite);
        out.links = o->array("links", kMaxWebRows, read_web_link);
        o.done();
        return out;
    });
}

ParseResult<WebInviteCreate> parse_web_invite_create(std::string_view body) noexcept {
    return parse_dto<WebInviteCreate>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"email", "login"});
        WebInviteCreate out;
        out.email = o->str("email", valid_title, "email");
        out.login = o->str_opt("login", valid_login, "login");
        o.done();
        return out;
    });
}

ParseResult<WebInviteCreated> parse_web_invite_created(std::string_view body) noexcept {
    return parse_dto<WebInviteCreated>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"url"});
        WebInviteCreated out;
        out.url = o->str("url", valid_web_url_or_empty, "url");
        o.done();
        return out;
    });
}

ParseResult<EnrollCodeCreate> parse_enroll_code_create(std::string_view body) noexcept {
    return parse_dto<EnrollCodeCreate>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"user_id", "ttl_s"});
        EnrollCodeCreate out;
        out.user_id = o->id("user_id");
        out.ttl_s = o->small_int_opt("ttl_s", 60, 600).value_or(600);
        o.done();
        return out;
    });
}

ParseResult<GogLoginStart> parse_gog_login_start(std::string_view body) noexcept {
    return parse_dto<GogLoginStart>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"login_id", "auth_url", "expires_at"});
        GogLoginStart out;
        out.login_id = o->str("login_id", valid_gog_login_id, "login_id");
        out.auth_url = o->str("auth_url", valid_gog_auth_url, "auth_url");
        out.expires_at = o->unix_ms("expires_at");
        o.done();
        return out;
    });
}

ParseResult<GogLoginFinish> parse_gog_login_finish(std::string_view body) noexcept {
    return parse_dto<GogLoginFinish>(body, 8192, [](const json::value& v) {
        Scope o(v, "", {"login_id", "redirect_url", "code"});
        GogLoginFinish out;
        out.login_id = o->str("login_id", valid_gog_login_id, "login_id");
        out.redirect_url = o->str_opt("redirect_url", valid_gog_redirect_url, "redirect_url");
        out.code = o->str_opt("code", valid_gog_code, "code");
        if (out.redirect_url.has_value() == out.code.has_value()) {
            invalid("", "wymagane dokładnie jedno z redirect_url i code");
        }
        o.done();
        return out;
    });
}

ParseResult<GogStatus> parse_gog_status(std::string_view body) noexcept {
    return parse_dto<GogStatus>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"state", "gog_user_id", "products_owned", "products_ingested", "last_library_refresh_at",
                 "next_check_at", "last_error"});
        GogStatus out;
        out.state = o->enum_of<GogAccountState>("state");
        out.gog_user_id = o->str_opt("gog_user_id", valid_gog_product_id, "gog_user_id");
        out.products_owned = o->small_int("products_owned", 0, 1'000'000);
        out.products_ingested = o->small_int("products_ingested", 0, 1'000'000);
        out.last_library_refresh_at = o->unix_ms_opt("last_library_refresh_at");
        out.next_check_at = o->unix_ms_opt("next_check_at");
        out.last_error = o->str_opt("last_error", valid_gog_last_error, "last_error");
        o.done();
        return out;
    });
}

ParseResult<GogSyncRequest> parse_gog_sync_request(std::string_view body) noexcept {
    return parse_dto<GogSyncRequest>(body, 32768, [](const json::value& v) {
        Scope o(v, "", {"job", "product_ids"});
        GogSyncRequest out;
        out.job = o->enum_of<ServerJobKind>("job");
        if (out.job != ServerJobKind::gog_library_refresh && out.job != ServerJobKind::gog_check) {
            invalid("/job", "tylko gog_library_refresh albo gog_check");
        }
        if (o->present("product_ids")) {
            if (out.job != ServerJobKind::gog_check) {
                invalid("/product_ids", "tylko dla gog_check");
            }
            auto ids =
                read_unique_strings(o->child("product_ids"), "/product_ids", 1000, valid_gog_product_id);
            auto sorted = ids;
            std::ranges::sort(sorted);
            if (std::ranges::adjacent_find(sorted) != sorted.end()) {
                invalid("/product_ids", "powtórzony identyfikator");
            }
            out.product_ids = std::move(ids);
        }
        o.done();
        return out;
    });
}

ParseResult<JobsCreated> parse_jobs_created(std::string_view body) noexcept {
    return parse_dto<JobsCreated>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"job_ids"});
        JobsCreated out;
        out.job_ids = o->array("job_ids", 1000, read_id);
        o.done();
        return out;
    });
}

ParseResult<SecretPut> parse_secret_put(std::string_view body) noexcept {
    return parse_dto<SecretPut>(body, 8192, [](const json::value& v) {
        Scope o(v, "", {"value"});
        SecretPut out;
        out.value = o->str("value", valid_secret_value, "wartość sekretu");
        o.done();
        return out;
    });
}

ParseResult<AdminUser> parse_admin_user(std::string_view body) noexcept {
    return parse_dto<AdminUser>(body, kMaxResponseBody,
                                [](const json::value& v) { return read_admin_user(v, ""); });
}

ParseResult<AdminUserPage> parse_admin_user_page(std::string_view body) noexcept {
    return parse_dto<AdminUserPage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "next_cursor"});
        AdminUserPage out;
        out.items = o->array("items", kMaxAdminPage, read_admin_user);
        o->require_present("next_cursor");
        out.next_cursor = o->str_opt("next_cursor", valid_page_cursor, "next_cursor");
        o.done();
        return out;
    });
}

ParseResult<EnrollCodeCreated> parse_enroll_code_created(std::string_view body) noexcept {
    return parse_dto<EnrollCodeCreated>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"id", "code", "user_id", "expires_at", "server_id", "cert_sha256", "enroll_uri"});
        EnrollCodeCreated out;
        out.id = o->id("id");
        out.code = o->str("code", valid_enroll_code, "kod rejestracji");
        out.user_id = o->id("user_id");
        out.expires_at = o->unix_ms("expires_at");
        out.server_id = o->str("server_id", valid_server_id, "server_id");
        out.cert_sha256 = o->str("cert_sha256", valid_sha256, "cert_sha256");
        out.enroll_uri = o->str("enroll_uri", valid_enroll_uri, "enroll_uri");
        o.done();
        return out;
    });
}

ParseResult<EnrollCodeList> parse_enroll_code_list(std::string_view body) noexcept {
    return parse_dto<EnrollCodeList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        EnrollCodeList out;
        out.items = o->array("items", kMaxEnrollCodes, read_enroll_code_info);
        o.done();
        return out;
    });
}

ParseResult<LibraryRootCreate> parse_library_root_create(std::string_view body) noexcept {
    return parse_dto<LibraryRootCreate>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"kind", "path", "label", "system_hint", "io_threads", "scan_interval_h"});
        LibraryRootCreate out;
        out.kind = o->enum_of<LibraryRootKind>("kind");
        out.path = o->str("path", valid_server_abs_path, "path");
        out.label = o->str_opt("label", valid_display_text, "label").value_or("");
        out.system_hint = o->str_opt("system_hint", valid_system_id, "system_hint");
        out.io_threads = o->small_int_opt("io_threads", 1, 4).value_or(2);
        out.scan_interval_h = o->small_int_opt("scan_interval_h", 1, 168).value_or(24);
        o.done();
        return out;
    });
}

ParseResult<LibraryRoot> parse_library_root(std::string_view body) noexcept {
    return parse_dto<LibraryRoot>(body, kMaxResponseBody,
                                  [](const json::value& v) { return read_library_root(v, ""); });
}

ParseResult<LibraryRootList> parse_library_root_list(std::string_view body) noexcept {
    return parse_dto<LibraryRootList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        LibraryRootList out;
        out.items = o->array("items", kMaxLibraryRoots, read_library_root);
        o.done();
        return out;
    });
}

ParseResult<AdminDevicePage> parse_admin_device_page(std::string_view body) noexcept {
    return parse_dto<AdminDevicePage>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items", "next_cursor"});
        AdminDevicePage out;
        out.items = o->array("items", kMaxAdminPage, read_admin_device);
        o->require_present("next_cursor");
        out.next_cursor = o->str_opt("next_cursor", valid_page_cursor, "next_cursor");
        o.done();
        return out;
    });
}

ParseResult<SecretStatusList> parse_secret_status_list(std::string_view body) noexcept {
    return parse_dto<SecretStatusList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        SecretStatusList out;
        out.items = o->array("items", 16, read_secret_status);
        o.done();
        return out;
    });
}

std::string to_json(const AdminUser& v) {
    return dump(to_value(v));
}

std::string to_json(const AdminUserPage& v) {
    return dump(json::object{{"items", items_of(v.items)}, {"next_cursor", opt_value(v.next_cursor)}});
}

std::string to_json(const AdminUserCreate& v) {
    json::object o{{"login", v.login}, {"password", v.password}, {"role", std::string(to_string(v.role))}};
    if (v.steam_id64) {
        o["steam_id64"] = *v.steam_id64;
    }
    return dump(o);
}

std::string to_json(const AdminUserPatch& v) {
    json::object o;
    if (v.role) {
        o["role"] = std::string(to_string(*v.role));
    }
    if (v.password) {
        o["password"] = *v.password;
    }
    if (v.steam_id64) {
        o["steam_id64"] = opt_value(*v.steam_id64);
    }
    if (v.disabled) {
        o["disabled"] = *v.disabled;
    }
    return dump(o);
}

std::string to_json(const ServerListen& v) {
    return dump(json::object{{"address", v.address},
                             {"port", v.port},
                             {"local_only", v.local_only},
                             {"addresses", json::array(v.addresses.begin(), v.addresses.end())}});
}

std::string to_json(const ServerListenChange& v) {
    return dump(json::object{{"address", v.address}, {"port", v.port}});
}

std::string to_json(const ServerUpdate& v) {
    return dump(json::object{
        {"version", v.version}, {"available", opt_value(v.available)}, {"failed", opt_value(v.failed)}});
}

std::string to_json(const WebAdminState& v) {
    return dump(json::object{{"google_ready", v.google_ready},
                             {"redirect_uri", v.redirect_uri},
                             {"invites", items_of(v.invites)},
                             {"links", items_of(v.links)}});
}

std::string to_json(const WebInviteCreate& v) {
    return dump(json::object{{"email", v.email}, {"login", opt_value(v.login)}});
}

std::string to_json(const WebInviteCreated& v) {
    return dump(json::object{{"url", v.url}});
}

std::string to_json(const EnrollCodeCreate& v) {
    return dump(json::object{{"user_id", v.user_id}, {"ttl_s", v.ttl_s}});
}

ParseResult<UserEnrollCodeCreate> parse_user_enroll_code_create(std::string_view body) noexcept {
    return parse_dto<UserEnrollCodeCreate>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"vault_transfer"});
        UserEnrollCodeCreate out;
        if (const json::value* vt = o->find("vault_transfer")) {
            out.vault_transfer = read_vault_box(*vt, "/vault_transfer", valid_vault_bytes<43>);
        }
        o.done();
        return out;
    });
}

ParseResult<VaultBox> parse_vault_box(std::string_view body) noexcept {
    return parse_dto<VaultBox>(
        body, 4096, [](const json::value& v) { return read_vault_box(v, "", valid_vault_bytes<43>); });
}

std::string to_json(const VaultBox& v) {
    return dump(json::object{{"nonce", v.nonce}, {"ciphertext", v.ciphertext}, {"tag", v.tag}});
}

std::string to_json(const UserEnrollCodeCreate& v) {
    json::object o;
    if (v.vault_transfer) {
        o["vault_transfer"] = json::object{{"nonce", v.vault_transfer->nonce},
                                           {"ciphertext", v.vault_transfer->ciphertext},
                                           {"tag", v.vault_transfer->tag}};
    }
    return dump(o);
}

std::string to_json(const EnrollCodeCreated& v) {
    return dump(json::object{{"id", v.id},
                             {"code", v.code},
                             {"user_id", v.user_id},
                             {"expires_at", v.expires_at},
                             {"server_id", v.server_id},
                             {"cert_sha256", v.cert_sha256},
                             {"enroll_uri", v.enroll_uri}});
}

std::string to_json(const EnrollCodeList& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

std::string to_json(const LibraryRoot& v) {
    return dump(to_value(v));
}

std::string to_json(const LibraryRootList& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

ParseResult<GogGameList> parse_gog_game_list(std::string_view body) noexcept {
    return parse_dto<GogGameList>(body, std::size_t{4} << 20U, [](const json::value& v) {
        Scope o(v, "", {"items"});
        GogGameList out;
        out.items = o->array("items", kMaxGogGames, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr,
                    {"product_id", "title", "build_id", "size", "download_bytes", "reused_bytes", "state",
                     "error"});
            GogGame x;
            x.product_id = g->str("product_id", valid_gog_product_id, "product_id");
            x.title = g->str("title", valid_display_text, "title");
            x.build_id = g->str_opt("build_id", valid_gog_product_id, "build_id");
            x.size = g->unix_ms_opt("size");  // liczba bajtów ≥ 0 w zakresie id
            x.download_bytes = g->unix_ms_opt("download_bytes");
            x.reused_bytes = g->unix_ms_opt("reused_bytes");
            x.state = g->enum_of<GogGameState>("state");
            x.error = g->str_opt("error", valid_display_text, "error");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const GogGameList& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const GogGame& g : v.items) {
        items.push_back(json::object{{"product_id", g.product_id},
                                     {"title", g.title},
                                     {"build_id", opt_value(g.build_id)},
                                     {"size", opt_value(g.size)},
                                     {"download_bytes", opt_value(g.download_bytes)},
                                     {"reused_bytes", opt_value(g.reused_bytes)},
                                     {"state", std::string(to_string(g.state))},
                                     {"error", opt_value(g.error)}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

ParseResult<GogExtraList> parse_gog_extra_list(std::string_view body) noexcept {
    return parse_dto<GogExtraList>(body, std::size_t{32} << 20U, [](const json::value& v) {
        Scope o(v, "", {"items"});
        GogExtraList out;
        out.items = o->array("items", kMaxGogExtras, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr,
                    {"product_id", "title", "extra_id", "name", "size", "class", "decision", "unavailable"});
            GogExtraItem x;
            x.product_id = g->str("product_id", valid_gog_product_id, "product_id");
            x.title = g->str("title", valid_display_text, "title");
            x.extra_id = g->str("extra_id", valid_gog_product_id, "extra_id");
            x.name = g->str("name", valid_display_text, "name");
            x.size = g->unix_ms("size");  // liczba bajtów ≥ 0 w zakresie id
            x.cls = g->enum_of<ExtrasClass>("class");
            x.decision = g->enum_of<ExtrasDecision>("decision");
            x.unavailable = g->boolean("unavailable");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const GogExtraList& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const GogExtraItem& x : v.items) {
        items.push_back(json::object{{"product_id", x.product_id},
                                     {"title", x.title},
                                     {"extra_id", x.extra_id},
                                     {"name", x.name},
                                     {"size", x.size},
                                     {"class", std::string(to_string(x.cls))},
                                     {"decision", std::string(to_string(x.decision))},
                                     {"unavailable", x.unavailable}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

ParseResult<AdminEmulatorList> parse_admin_emulator_list(std::string_view body) noexcept {
    return parse_dto<AdminEmulatorList>(body, std::size_t{1} << 20U, [](const json::value& v) {
        Scope o(v, "", {"items"});
        AdminEmulatorList out;
        out.items = o->array("items", 1024, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr,
                    {"id", "core", "title", "source", "update_policy", "version", "size", "release_id",
                     "previous_version", "pending_id", "pending_version", "pending_sha256", "hold_reason"});
            AdminEmulatorItem x;
            x.id = g->str("id", valid_display_text, "id");
            x.core = g->boolean("core");
            x.title = g->str("title", valid_display_text, "title");
            x.source = g->str("source", valid_display_text, "source");
            x.update_policy = g->enum_of<UpdatePolicy>("update_policy");
            x.version = g->str_opt("version", valid_display_text, "version");
            x.size = g->unix_ms_opt("size");  // liczba bajtów ≥ 0 w zakresie id
            x.release_id = g->id_opt("release_id");
            x.previous_version = g->str_opt("previous_version", valid_display_text, "previous_version");
            x.pending_id = g->id_opt("pending_id");
            x.pending_version = g->str_opt("pending_version", valid_display_text, "pending_version");
            x.pending_sha256 = g->str_opt("pending_sha256", valid_sha256, "pending_sha256");
            x.hold_reason = g->enum_opt<ReleaseHoldReason>("hold_reason");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const AdminEmulatorList& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const AdminEmulatorItem& x : v.items) {
        json::value hold(nullptr);
        if (x.hold_reason) {
            hold = std::string(to_string(*x.hold_reason));
        }
        items.push_back(json::object{{"id", x.id},
                                     {"core", x.core},
                                     {"title", x.title},
                                     {"source", x.source},
                                     {"update_policy", std::string(to_string(x.update_policy))},
                                     {"version", opt_value(x.version)},
                                     {"size", opt_value(x.size)},
                                     {"release_id", opt_value(x.release_id)},
                                     {"previous_version", opt_value(x.previous_version)},
                                     {"pending_id", opt_value(x.pending_id)},
                                     {"pending_version", opt_value(x.pending_version)},
                                     {"pending_sha256", opt_value(x.pending_sha256)},
                                     {"hold_reason", std::move(hold)}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

ParseResult<AdminBios> parse_admin_bios(std::string_view body) noexcept {
    return parse_dto<AdminBios>(body, std::size_t{4} << 20U, [](const json::value& v) {
        Scope o(v, "", {"folder", "items"});
        AdminBios out;
        out.folder = o->str_opt("folder", valid_server_abs_path, "folder");
        out.items = o->array("items", 4096, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr, {"path", "required", "used_by", "size", "state"});
            AdminBiosItem x;
            x.path = g->str("path", valid_display_text, "path");
            x.required = g->boolean("required");
            x.used_by = read_unique_strings(g->child("used_by"), ptr + "/used_by", 512, valid_display_text);
            x.size = g->unix_ms_opt("size");  // liczba bajtów ≥ 0 w zakresie id
            x.state = g->enum_opt<BiosVerification>("state");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const AdminBios& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const AdminBiosItem& x : v.items) {
        json::value state(nullptr);
        if (x.state) {
            state = std::string(to_string(*x.state));
        }
        items.push_back(json::object{{"path", x.path},
                                     {"required", x.required},
                                     {"used_by", json::array(x.used_by.begin(), x.used_by.end())},
                                     {"size", opt_value(x.size)},
                                     {"state", std::move(state)}});
    }
    return dump(json::object{{"folder", opt_value(v.folder)}, {"items", std::move(items)}});
}

ParseResult<AdminUnused> parse_admin_unused(std::string_view body) noexcept {
    return parse_dto<AdminUnused>(body, std::size_t{4} << 20U, [](const json::value& v) {
        Scope o(v, "", {"held", "count", "bytes", "items"});
        AdminUnused out;
        out.held = o->boolean("held");
        out.count = o->unix_ms("count");  // liczba ≥ 0 w zakresie id
        out.bytes = o->unix_ms("bytes");
        out.items = o->array("items", 2000, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr, {"title", "kind", "label", "size", "replaced"});
            AdminUnusedItem x;
            x.title = g->str("title", valid_display_text, "title");
            x.kind = g->enum_of<PackageKind>("kind");
            x.label = g->str("label", valid_display_text, "label");
            x.size = g->unix_ms("size");
            x.replaced = g->boolean("replaced");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const AdminUnused& v) {
    json::array items;
    items.reserve(v.items.size());
    for (const AdminUnusedItem& x : v.items) {
        items.push_back(json::object{{"title", x.title},
                                     {"kind", std::string(to_string(x.kind))},
                                     {"label", x.label},
                                     {"size", x.size},
                                     {"replaced", x.replaced}});
    }
    return dump(
        json::object{{"held", v.held}, {"count", v.count}, {"bytes", v.bytes}, {"items", std::move(items)}});
}

ParseResult<AdminBackup> parse_admin_backup(std::string_view body) noexcept {
    return parse_dto<AdminBackup>(body, std::size_t{256} << 10U, [](const json::value& v) {
        Scope o(v, "", {"folder", "running", "error", "copies"});
        AdminBackup out;
        out.folder = o->str_opt("folder", valid_server_abs_path, "folder");
        out.running = o->boolean("running");
        out.error = o->str_opt("error", valid_display_text, "error");
        out.copies = o->array("copies", 1024, [](const json::value& e, const std::string& ptr) {
            Scope g(e, ptr, {"name", "at", "size", "delivered"});
            AdminBackupCopy x;
            x.name = g->str("name", valid_display_text, "name");
            x.at = g->unix_ms("at");
            x.size = g->unix_ms("size");  // liczba bajtów ≥ 0 w zakresie id
            x.delivered = g->boolean("delivered");
            g.done();
            return x;
        });
        o.done();
        return out;
    });
}

std::string to_json(const AdminBackup& v) {
    json::array copies;
    copies.reserve(v.copies.size());
    for (const AdminBackupCopy& x : v.copies) {
        copies.push_back(
            json::object{{"name", x.name}, {"at", x.at}, {"size", x.size}, {"delivered", x.delivered}});
    }
    return dump(json::object{{"folder", opt_value(v.folder)},
                             {"running", v.running},
                             {"error", opt_value(v.error)},
                             {"copies", std::move(copies)}});
}

ParseResult<ReleaseApprove> parse_release_approve(std::string_view body) noexcept {
    return parse_dto<ReleaseApprove>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"expected_sha256"});
        ReleaseApprove out;
        out.expected_sha256 = o->str("expected_sha256", valid_sha256, "expected_sha256");
        o.done();
        return out;
    });
}

std::string to_json(const ReleaseApprove& v) {
    return dump(json::object{{"expected_sha256", v.expected_sha256}});
}

ParseResult<GogExtraDecision> parse_gog_extra_decision(std::string_view body) noexcept {
    return parse_dto<GogExtraDecision>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"download"});
        GogExtraDecision out;
        out.download = o->boolean("download");
        o.done();
        return out;
    });
}

std::string to_json(const GogExtraDecision& v) {
    return dump(json::object{{"download", v.download}});
}

ParseResult<GogExtrasFolder> parse_gog_extras_folder(std::string_view body) noexcept {
    return parse_dto<GogExtrasFolder>(body, 4096, [](const json::value& v) {
        Scope o(v, "", {"path"});
        GogExtrasFolder out;
        o->require_present("path");
        out.path = o->str_opt("path", valid_server_abs_path, "path");
        o.done();
        return out;
    });
}

std::string to_json(const GogExtrasFolder& v) {
    return dump(json::object{{"path", opt_value(v.path)}});
}

ParseResult<GogVerifyStatus> parse_gog_verify_status(std::string_view body) noexcept {
    return parse_dto<GogVerifyStatus>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "",
                {"chunks_total", "chunks_verified", "bad_total", "last_bad_at", "orphan_files",
                 "orphan_bytes", "scanned_at", "micro_deleted", "micro_bytes", "job_state"});
        GogVerifyStatus out;
        out.chunks_total = o->unix_ms("chunks_total");  // liczba ≥ 0 w zakresie id
        out.chunks_verified = o->unix_ms("chunks_verified");
        out.bad_total = o->unix_ms("bad_total");
        o->require_present("last_bad_at");
        out.last_bad_at = o->unix_ms_opt("last_bad_at");
        out.orphan_files = o->unix_ms("orphan_files");
        out.orphan_bytes = o->unix_ms("orphan_bytes");
        o->require_present("scanned_at");
        out.scanned_at = o->unix_ms_opt("scanned_at");
        out.micro_deleted = o->unix_ms("micro_deleted");
        out.micro_bytes = o->unix_ms("micro_bytes");
        o->require_present("job_state");
        out.job_state = o->enum_opt<ServerJobState>("job_state");
        o.done();
        return out;
    });
}

std::string to_json(const GogVerifyStatus& v) {
    json::value state = nullptr;
    if (v.job_state) {
        state = std::string(to_string(*v.job_state));
    }
    return dump(json::object{{"chunks_total", v.chunks_total},
                             {"chunks_verified", v.chunks_verified},
                             {"bad_total", v.bad_total},
                             {"last_bad_at", opt_value(v.last_bad_at)},
                             {"orphan_files", v.orphan_files},
                             {"orphan_bytes", v.orphan_bytes},
                             {"scanned_at", opt_value(v.scanned_at)},
                             {"micro_deleted", v.micro_deleted},
                             {"micro_bytes", v.micro_bytes},
                             {"job_state", state}});
}

std::string to_json(const LibraryRootCreate& v) {
    return dump(json::object{{"kind", std::string(to_string(v.kind))},
                             {"path", v.path},
                             {"label", v.label},
                             {"system_hint", opt_value(v.system_hint)},
                             {"io_threads", v.io_threads},
                             {"scan_interval_h", v.scan_interval_h}});
}

std::string to_json(const AdminDevicePage& v) {
    return dump(json::object{{"items", items_of(v.items)}, {"next_cursor", opt_value(v.next_cursor)}});
}

std::string to_json(const SecretStatusList& v) {
    return dump(json::object{{"items", items_of(v.items)}});
}

std::string to_json(const SecretPut& v) {
    return dump(json::object{{"value", v.value}});
}

std::string to_json(const GogLoginStart& v) {
    return dump(
        json::object{{"login_id", v.login_id}, {"auth_url", v.auth_url}, {"expires_at", v.expires_at}});
}

std::string to_json(const GogLoginFinish& v) {
    json::object o{{"login_id", v.login_id}};
    if (v.redirect_url) {
        o["redirect_url"] = *v.redirect_url;
    }
    if (v.code) {
        o["code"] = *v.code;
    }
    return dump(o);
}

std::string to_json(const GogStatus& v) {
    return dump(json::object{{"state", std::string(to_string(v.state))},
                             {"gog_user_id", opt_value(v.gog_user_id)},
                             {"products_owned", v.products_owned},
                             {"products_ingested", v.products_ingested},
                             {"last_library_refresh_at", opt_value(v.last_library_refresh_at)},
                             {"next_check_at", opt_value(v.next_check_at)},
                             {"last_error", opt_value(v.last_error)}});
}

std::string to_json(const GogSyncRequest& v) {
    json::object o{{"job", std::string(to_string(v.job))}};
    if (v.product_ids) {
        o["product_ids"] = json::array(v.product_ids->begin(), v.product_ids->end());
    }
    return dump(o);
}

std::string to_json(const JobsCreated& v) {
    return dump(json::object{{"job_ids", json::array(v.job_ids.begin(), v.job_ids.end())}});
}

const SettingSpec* setting_spec(std::string_view key) noexcept {
    const auto it = std::ranges::find(kSettings, key, &SettingSpec::key);
    return it == kSettings.end() ? nullptr : &*it;
}

ParseResult<Job> parse_job(std::string_view body) noexcept {
    return parse_dto<Job>(body, kMaxResponseBody, [](const json::value& v) { return read_job(v, ""); });
}

ParseResult<JobPage> parse_job_page(std::string_view body) noexcept {
    return parse_dto<JobPage>(body, std::size_t{16} << 20U, [](const json::value& v) {
        Scope o(v, "", {"items", "next_cursor"});
        JobPage out;
        out.items = o->array("items", kMaxAdminPage, read_job);
        o->require_present("next_cursor");
        out.next_cursor = o->str_opt("next_cursor", valid_page_cursor, "next_cursor");
        o.done();
        return out;
    });
}

ParseResult<JobCreate> parse_job_create(std::string_view body) noexcept {
    return parse_dto<JobCreate>(body, 1024, [](const json::value& v) {
        Scope o(v, "", {"kind", "target"});
        JobCreate out;
        out.kind = o->enum_of<ServerJobKind>("kind");
        out.target = o->str_opt("target", valid_job_target, "target");
        o.done();
        return out;
    });
}

ParseResult<SettingsView> parse_settings_view(std::string_view body) noexcept {
    return parse_dto<SettingsView>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"values", "defaults"});
        SettingsView out;
        out.values = read_settings<Settings>(o->child("values"), "/values", false);
        out.defaults = read_settings<Settings>(o->child("defaults"), "/defaults", false);
        o.done();
        return out;
    });
}

ParseResult<SettingsPatch> parse_settings_patch(std::string_view body) noexcept {
    return parse_dto<SettingsPatch>(body, 8192, [](const json::value& v) {
        SettingsPatch out;
        out.changes = read_settings<std::map<std::string, std::optional<int>, std::less<>>>(v, "", true);
        if (out.changes.empty()) {
            invalid("", "co najmniej jedno ustawienie");
        }
        return out;
    });
}

std::string to_json(const Job& v) {
    return dump(to_value(v));
}

std::string to_json(const JobPage& v) {
    return dump(json::object{{"items", items_of(v.items)}, {"next_cursor", opt_value(v.next_cursor)}});
}

std::string to_json(const JobCreate& v) {
    json::object o{{"kind", std::string(to_string(v.kind))}};
    if (v.target) {
        o["target"] = *v.target;
    }
    return dump(o);
}

std::string to_json(const SettingsView& v) {
    return dump(json::object{{"values", settings_value(v.values)}, {"defaults", settings_value(v.defaults)}});
}

std::string to_json(const SettingsPatch& v) {
    json::object o;
    for (const auto& [k, val] : v.changes) {
        o[k] = val ? json::value(*val) : json::value(nullptr);
    }
    return dump(o);
}

// --- Zapisy gier (6c) ---

bool valid_save_game(std::string_view s) noexcept {
    return valid_word64(s);
}

bool valid_sha256_hex(std::string_view s) noexcept {
    return valid_sha256(s);
}

namespace {

bool valid_save_name(std::string_view s) noexcept {
    // Windows obcina końcową kropkę i spację, więc `a.` i `a` byłyby tam jednym plikiem.
    return s.size() <= 200 && valid_rel_path(s) && !s.ends_with('.') && !s.ends_with(' ') &&
           s.find("./") == std::string_view::npos && s.find(" /") == std::string_view::npos;
}

bool valid_device_label(std::string_view s) noexcept {
    return s.size() <= 1024;
}

SaveBundleKey read_save_key(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"family", "core", "slot", "kind"});
    SaveBundleKey out;
    out.family = o->str("family", valid_word32, "family");
    out.core = o->str("core", valid_word64, "core");
    out.slot = o->small_int("slot", 1, kSaveSlots);
    out.kind = o->enum_of<SaveKind>("kind");
    o.done();
    return out;
}

std::string read_sha(const json::value& v, const std::string& ptr) {
    if (!v.is_string() || !valid_sha256(std::string_view{v.get_string()})) {
        invalid(ptr, "niepoprawna wartość: sha256");
    }
    return std::string(std::string_view{v.get_string()});
}

std::vector<SaveFile> read_save_files(Obj& o) {
    auto out = o.array("files", kMaxSaveFiles, [](const json::value& v, const std::string& ptr) {
        Scope e(v, ptr, {"name", "size", "mtime", "chunks"});
        SaveFile f;
        f.name = e->str("name", valid_save_name, "ścieżka względna");
        f.size = e->unix_ms("size");
        f.mtime = e->unix_ms("mtime");
        f.chunks = e->array("chunks", static_cast<std::size_t>(kMaxSaveBundle / kSaveChunk), read_sha);
        e.done();
        if (f.size > kMaxSaveBundle ||
            static_cast<std::int64_t>(f.chunks.size()) != (f.size + kSaveChunk - 1) / kSaveChunk) {
            invalid(ptr, "liczba kawałków nie zgadza się z rozmiarem");
        }
        return f;
    });
    // Dwie nazwy różniące się wielkością liter to na Windows jeden plik.
    std::set<std::string> names;
    std::int64_t total = 0;
    for (const SaveFile& f : out) {
        total += f.size;
        std::string name = f.name;
        std::ranges::transform(name, name.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        if (!names.insert(std::move(name)).second || total > kMaxSaveBundle) {
            invalid("/files", "powtórzona nazwa albo za duża paczka");
        }
    }
    for (const std::string& name : names) {
        for (auto i = name.find('/'); i != std::string::npos; i = name.find('/', i + 1)) {
            if (names.contains(name.substr(0, i))) {
                invalid("/files", "nazwa jest jednocześnie plikiem i folderem");
            }
        }
    }
    return out;
}

SaveSlot read_save_slot(const json::value& v, const std::string& ptr) {
    Scope o(v, ptr, {"slot", "at"});
    SaveSlot out;
    out.slot = o->small_int("slot", 1, kSaveSlots);
    out.at = o->unix_ms("at");
    o.done();
    return out;
}

json::object save_slot_value(const SaveSlot& s) {
    return {{"slot", s.slot}, {"at", s.at}};
}

json::object save_key_value(const SaveBundleKey& k) {
    return {{"family", k.family}, {"core", k.core}, {"slot", k.slot}, {"kind", to_string(k.kind)}};
}

json::array save_files_value(const std::vector<SaveFile>& files) {
    json::array out;
    out.reserve(files.size());
    for (const SaveFile& f : files) {
        out.emplace_back(json::object{
            {"name", f.name}, {"size", f.size}, {"mtime", f.mtime}, {"chunks", names_value(f.chunks)}});
    }
    return out;
}

}  // namespace

ParseResult<SaveChanges> parse_save_changes(std::string_view body) noexcept {
    return parse_dto<SaveChanges>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"items"});
        SaveChanges out;
        out.items = o->array("items", kMaxSaveChanges, [](const json::value& i, const std::string& ptr) {
            Scope e(i, ptr, {"game", "key", "version"});
            SaveChange c;
            c.game = e->str("game", valid_save_game, "game");
            c.key = read_save_key(e->child("key"), child_pointer(ptr, "key"));
            c.version = e->id("version");
            e.done();
            return c;
        });
        o.done();
        return out;
    });
}

ParseResult<SaveList> parse_save_list(std::string_view body) noexcept {
    return parse_dto<SaveList>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"bundles", "active"});
        SaveList out;
        out.active = read_save_slot(o->child("active"), "/active");
        out.bundles = o->array("bundles", kMaxSaveBundles, [](const json::value& b, const std::string& ptr) {
            Scope e(b, ptr, {"key", "versions"});
            SaveBundle bundle;
            bundle.key = read_save_key(e->child("key"), child_pointer(ptr, "key"));
            bundle.versions =
                e->array("versions", kMaxSaveVersions, [](const json::value& i, const std::string& p) {
                    Scope s(i, p, {"id", "saved_at", "device", "files", "size"});
                    SaveVersion version;
                    version.id = s->id("id");
                    version.saved_at = s->unix_ms("saved_at");
                    version.device = s->str("device", valid_device_label, "device");
                    version.files = s->unix_ms("files");
                    version.size = s->unix_ms("size");
                    s.done();
                    return version;
                });
            e.done();
            if (bundle.versions.empty()) {
                invalid(ptr, "paczka bez wersji");
            }
            return bundle;
        });
        o.done();
        return out;
    });
}

ParseResult<SaveSlot> parse_save_slot(std::string_view body) noexcept {
    return parse_dto<SaveSlot>(body, request_limit(RouteId::putSaveSlot),
                               [](const json::value& v) { return read_save_slot(v, ""); });
}

ParseResult<SaveFiles> parse_save_files(std::string_view body) noexcept {
    return parse_dto<SaveFiles>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"files"});
        SaveFiles out{read_save_files(*o)};
        o.done();
        return out;
    });
}

ParseResult<SaveCommit> parse_save_commit(std::string_view body) noexcept {
    return parse_dto<SaveCommit>(body, request_limit(RouteId::commitSave), [](const json::value& v) {
        Scope o(v, "", {"key", "base", "files"});
        SaveCommit out;
        out.key = read_save_key(o->child("key"), "/key");
        out.base = o->unix_ms("base");
        out.files = read_save_files(*o);
        if (out.files.empty() && out.key.kind == SaveKind::saves) {
            invalid("/files", "pusta lista nie usuwa zapisów");
        }
        o.done();
        return out;
    });
}

ParseResult<SaveCommitResult> parse_save_commit_result(std::string_view body) noexcept {
    return parse_dto<SaveCommitResult>(body, kMaxResponseBody, [](const json::value& v) {
        Scope o(v, "", {"version", "missing"});
        SaveCommitResult out;
        out.version = o->unix_ms("version");
        out.missing = o->array(
            "missing", kMaxSaveFiles + static_cast<std::size_t>(kMaxSaveBundle / kSaveChunk), read_sha);
        o.done();
        return out;
    });
}

std::string to_json(const SaveChanges& v) {
    json::array items;
    for (const SaveChange& c : v.items) {
        items.emplace_back(
            json::object{{"game", c.game}, {"key", save_key_value(c.key)}, {"version", c.version}});
    }
    return dump(json::object{{"items", std::move(items)}});
}

std::string to_json(const SaveList& v) {
    json::array bundles;
    for (const SaveBundle& b : v.bundles) {
        json::array versions;
        for (const SaveVersion& i : b.versions) {
            versions.emplace_back(json::object{{"id", i.id},
                                               {"saved_at", i.saved_at},
                                               {"device", i.device},
                                               {"files", i.files},
                                               {"size", i.size}});
        }
        bundles.emplace_back(json::object{{"key", save_key_value(b.key)}, {"versions", std::move(versions)}});
    }
    return dump(json::object{{"bundles", std::move(bundles)}, {"active", save_slot_value(v.active)}});
}

std::string to_json(const SaveSlot& v) {
    return dump(save_slot_value(v));
}

std::string to_json(const SaveFiles& v) {
    return dump(json::object{{"files", save_files_value(v.files)}});
}

std::string to_json(const SaveCommit& v) {
    return dump(
        json::object{{"key", save_key_value(v.key)}, {"base", v.base}, {"files", save_files_value(v.files)}});
}

std::string to_json(const SaveCommitResult& v) {
    return dump(json::object{{"version", v.version}, {"missing", names_value(v.missing)}});
}

}  // namespace es::api
