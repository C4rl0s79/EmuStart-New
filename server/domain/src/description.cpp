#include "es/srv/domain/description.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace es::srv::domain {

namespace {

constexpr char32_t kReplacement = 0xFFFD;

// ------------------------------------------------------------------------------------------------ UTF-8
void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

// Jeden punkt kodowy od `i`; niepoprawna sekwencja (także nadmiarowa, surogat, > U+10FFFF) → U+FFFD i 1 bajt.
char32_t next_utf8(std::string_view s, std::size_t& i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80U) {
        ++i;
        return b0;
    }
    std::size_t len = 0;
    char32_t cp = 0;
    char32_t min = 0;
    if ((b0 & 0xE0U) == 0xC0U) {
        len = 2;
        cp = b0 & 0x1FU;
        min = 0x80;
    } else if ((b0 & 0xF0U) == 0xE0U) {
        len = 3;
        cp = b0 & 0x0FU;
        min = 0x800;
    } else if ((b0 & 0xF8U) == 0xF0U) {
        len = 4;
        cp = b0 & 0x07U;
        min = 0x10000;
    } else {
        ++i;
        return kReplacement;
    }
    if (i + len > s.size()) {
        ++i;
        return kReplacement;
    }
    for (std::size_t k = 1; k < len; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0U) != 0x80U) {
            ++i;
            return kReplacement;
        }
        cp = (cp << 6U) | (b & 0x3FU);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        ++i;
        return kReplacement;
    }
    i += len;
    return cp;
}

bool is_space(char32_t cp) noexcept {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == 0xA0;
}

// Znaki usuwane z wyniku: sterujące C0/C1, DEL, miękki dywiz, sterowanie kierunkiem tekstu (podszywanie się).
bool is_dropped(char32_t cp) noexcept {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD || cp == 0x200E || cp == 0x200F ||
           (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF;
}

char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool ascii_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool ascii_alnum(char c) noexcept {
    return ascii_alpha(c) || (c >= '0' && c <= '9');
}

bool iequals_prefix(std::string_view s, std::size_t at, std::string_view word) noexcept {
    if (at + word.size() > s.size()) {
        return false;
    }
    for (std::size_t k = 0; k < word.size(); ++k) {
        if (ascii_lower(s[at + k]) != word[k]) {
            return false;
        }
    }
    return true;
}

// ------------------------------------------------------------------------------------------------ encje
struct NamedEntity {
    std::string_view name;
    char32_t cp;
};
constexpr std::array<NamedEntity, 32> kEntities{{
    {"amp", '&'},      {"lt", '<'},        {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
    {"nbsp", 0xA0},    {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018},
    {"rsquo", 0x2019}, {"ldquo", 0x201C},  {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"laquo", 0xAB},
    {"raquo", 0xBB},   {"bull", 0x2022},   {"middot", 0xB7},  {"copy", 0xA9},    {"reg", 0xAE},
    {"trade", 0x2122}, {"deg", 0xB0},      {"times", 0xD7},   {"divide", 0xF7},  {"euro", 0x20AC},
    {"pound", 0xA3},   {"yen", 0xA5},      {"cent", 0xA2},    {"sect", 0xA7},    {"para", 0xB6},
    {"shy", 0xAD},     {"iexcl", 0xA1},
}};

// Encja od `i` (s[i] == '&'). Zwraca punkt kodowy i przesuwa `i`; brak encji → nullopt, `i` bez zmian.
std::optional<char32_t> decode_entity(std::string_view s, std::size_t& i) {
    std::size_t j = i + 1;
    if (j < s.size() && s[j] == '#') {
        ++j;
        const bool hex = j < s.size() && (s[j] == 'x' || s[j] == 'X');
        if (hex) {
            ++j;
        }
        const std::size_t start = j;
        std::uint32_t value = 0;
        bool overflow = false;
        while (j < s.size()) {
            const char c = s[j];
            std::uint32_t digit = 0;
            if (c >= '0' && c <= '9') {
                digit = static_cast<std::uint32_t>(c - '0');
            } else if (hex && ascii_lower(c) >= 'a' && ascii_lower(c) <= 'f') {
                digit = static_cast<std::uint32_t>(ascii_lower(c) - 'a' + 10);
            } else {
                break;
            }
            value = (value * (hex ? 16U : 10U)) + digit;
            overflow = overflow || value > 0x10FFFFU;
            ++j;
        }
        if (j == start) {
            return std::nullopt;
        }
        if (j < s.size() && s[j] == ';') {
            ++j;
        }
        i = j;
        if (overflow || value == 0 || (value >= 0xD800 && value <= 0xDFFF)) {
            return kReplacement;
        }
        return static_cast<char32_t>(value);
    }
    const std::size_t start = j;
    while (j < s.size() && ascii_alnum(s[j]) && j - start < 16) {
        ++j;
    }
    if (j == start || j >= s.size() || s[j] != ';') {
        return std::nullopt;
    }
    const std::string_view name = s.substr(start, j - start);
    for (const NamedEntity& e : kEntities) {
        if (e.name == name) {
            i = j + 1;
            return e.cp;
        }
    }
    return std::nullopt;
}

// --------------------------------------------------------------------------------------------- budowanie
class Builder {
public:
    void text(std::string_view s) {
        std::size_t i = 0;
        while (i < s.size()) {
            char32_t cp = 0;
            if (s[i] == '&') {
                std::size_t j = i;
                if (const auto e = decode_entity(s, j)) {
                    cp = *e;
                    i = j;
                } else {
                    cp = '&';
                    ++i;
                }
            } else {
                cp = next_utf8(s, i);
            }
            put(cp);
        }
    }

    void start_block(api::DescriptionBlockType type) {
        end_block();
        type_ = type;
    }

    // `<br>`: nowa linia w tym samym akapicie; drugi `<br>` bez tekstu pomiędzy kończy akapit (5c-17: lista
    // „Zawiera:” GOG to linie z `<br>`, nie osobne akapity).
    void line_break() {
        if (pending_break_ || spans_.empty()) {
            end_block();
            return;
        }
        pending_break_ = true;
    }

    void end_block() {
        pending_break_ = false;
        if (!spans_.empty() && blocks_.size() < api::kMaxDescriptionBlocks) {
            // Spacja na końcu bloku nie ma znaczenia.
            blocks_.push_back(api::DescriptionBlock{type_, std::move(spans_)});
        }
        spans_.clear();
        pending_space_ = false;
        newlines_ = 0;
    }

    void bold(bool on) { depth(bold_, on); }
    void italic(bool on) { depth(italic_, on); }

    std::vector<api::DescriptionBlock> finish() {
        end_block();
        return std::move(blocks_);
    }

private:
    static void depth(int& d, bool on) {
        if (on) {
            d = std::min(d + 1, 64);
        } else if (d > 0) {
            --d;
        }
    }

    void put(char32_t cp) {
        if (is_space(cp)) {
            pending_space_ = !spans_.empty();
            newlines_ += cp == '\n' ? 1 : 0;
            // Pusta linia w tekście (ręczny opis, opisy bez znaczników) dzieli akapity.
            if (newlines_ >= 2 && type_ == api::DescriptionBlockType::paragraph) {
                end_block();
            }
            return;
        }
        newlines_ = 0;
        if (is_dropped(cp)) {
            return;
        }
        if (pending_break_) {
            pending_break_ = false;
            pending_space_ = false;
            emit('\n');
        }
        if (pending_space_) {
            pending_space_ = false;
            // Spacja zostaje w poprzednim spanie: przy zmianie stylu nowy span nie zaczyna się od niej.
            if (!spans_.empty() && span_chars_ < api::kMaxSpanChars) {
                spans_.back().t.push_back(' ');
                ++span_chars_;
            } else {
                emit(' ');
            }
        }
        emit(cp);
    }

    void emit(char32_t cp) {
        const bool b = bold_ > 0;
        const bool it = italic_ > 0;
        if (spans_.empty() || spans_.back().b != b || spans_.back().i != it ||
            span_chars_ >= api::kMaxSpanChars) {
            if (spans_.size() >= api::kMaxDescriptionSpans) {
                const api::DescriptionBlockType type = type_;
                end_block();
                type_ = type;  // dalszy ciąg tego samego bloku w nowym bloku
            }
            if (cp == ' ' && spans_.empty()) {
                return;  // blok nie zaczyna się od spacji
            }
            spans_.push_back(api::DescriptionSpan{{}, b, it});
            span_chars_ = 0;
        }
        append_utf8(spans_.back().t, cp);
        ++span_chars_;
    }

    std::vector<api::DescriptionBlock> blocks_;
    std::vector<api::DescriptionSpan> spans_;
    api::DescriptionBlockType type_ = api::DescriptionBlockType::paragraph;
    std::size_t span_chars_ = 0;
    int bold_ = 0;
    int italic_ = 0;
    bool pending_space_ = false;
    bool pending_break_ = false;  // `<br>` czeka na następny znak tekstu
    int newlines_ = 0;
};

// Elementy, których zawartość nigdy nie jest tekstem opisu (wykonywalne, niewidoczne, osadzone dokumenty).
constexpr std::array<std::string_view, 17> kDropContent{
    "script",   "style", "template", "svg",     "math",     "iframe", "object", "embed",    "noscript",
    "textarea", "title", "xmp",      "noembed", "noframes", "select", "head",   "plaintext"};

bool drops_content(std::string_view name) {
    return std::ranges::find(kDropContent, name) != kDropContent.end();
}

bool is_block_container(std::string_view name) {
    static constexpr std::array<std::string_view, 12> kBlocks{
        "p", "div", "section", "article", "blockquote", "center", "table", "tr", "td", "th", "pre", "dd"};
    return std::ranges::find(kBlocks, name) != kBlocks.end();
}

bool is_heading(std::string_view name) {
    return name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6';
}

// Koniec znacznika od `i` (za nazwą): pomija wartości atrybutów w cudzysłowach. npos = znacznik niezamknięty.
std::size_t tag_end(std::string_view s, std::size_t i) {
    char quote = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (quote != 0) {
            if (c == quote) {
                quote = 0;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i;
        }
    }
    return std::string_view::npos;
}

// Początek `</name` (bez rozróżniania wielkości liter) zakończonego białym znakiem, `/` albo `>`.
std::size_t find_end_tag(std::string_view s, std::size_t from, std::string_view name) {
    for (std::size_t i = s.find('<', from); i != std::string_view::npos; i = s.find('<', i + 1)) {
        if (i + 1 < s.size() && s[i + 1] == '/' && iequals_prefix(s, i + 2, name)) {
            const std::size_t after = i + 2 + name.size();
            if (after >= s.size() || s[after] == '>' || s[after] == '/' ||
                is_space(static_cast<unsigned char>(s[after]))) {
                return i;
            }
        }
    }
    return std::string_view::npos;
}

void handle_tag(Builder& out, std::string_view name, bool closing, bool self_closing) {
    if (name == "b" || name == "strong") {
        if (!self_closing) {
            out.bold(!closing);
        }
    } else if (name == "i" || name == "em") {
        if (!self_closing) {
            out.italic(!closing);
        }
    } else if (name == "br") {
        out.line_break();
    } else if (name == "hr" || name == "ul" || name == "ol") {
        out.end_block();
    } else if (name == "li") {
        if (closing) {
            out.start_block(api::DescriptionBlockType::paragraph);
        } else {
            out.start_block(api::DescriptionBlockType::list_item);
        }
    } else if (is_heading(name)) {
        out.start_block(closing ? api::DescriptionBlockType::paragraph : api::DescriptionBlockType::heading);
    } else if (is_block_container(name)) {
        out.start_block(api::DescriptionBlockType::paragraph);
    }
    // Pozostałe znaczniki (a, img, span, font...) znikają; ich tekst zostaje.
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

}  // namespace

std::vector<api::DescriptionBlock> sanitize_description(std::string_view html) {
    if (html.size() > kMaxDescriptionInput) {
        html = html.substr(0, kMaxDescriptionInput);
    }
    Builder out;
    std::size_t i = 0;
    std::size_t text_start = 0;
    const auto flush_text = [&](std::size_t end) {
        if (end > text_start) {
            out.text(html.substr(text_start, end - text_start));
        }
    };
    while (i < html.size()) {
        if (html[i] != '<' || i + 1 >= html.size()) {
            ++i;
            continue;
        }
        const char next = html[i + 1];
        const bool end_tag = next == '/';
        const bool starts_tag =
            ascii_alpha(next) || (end_tag && i + 2 < html.size() && ascii_alpha(html[i + 2]));
        if (next == '!' || next == '?' || (end_tag && !starts_tag)) {
            flush_text(i);
            std::size_t stop = std::string_view::npos;
            if (html.substr(i).starts_with("<!--")) {
                const std::size_t close = html.find("-->", i + 4);
                stop = close == std::string_view::npos ? close : close + 2;
            } else {
                stop = html.find('>', i + 1);
            }
            i = stop == std::string_view::npos ? html.size() : stop + 1;
            text_start = i;
            continue;
        }
        if (!starts_tag) {
            ++i;  // samotne „<” to zwykły tekst
            continue;
        }
        flush_text(i);
        std::size_t j = i + (end_tag ? 2 : 1);
        std::string name;
        while (j < html.size() && ascii_alnum(html[j]) && name.size() < 32) {
            name.push_back(ascii_lower(html[j]));
            ++j;
        }
        const std::size_t close = tag_end(html, j);
        if (close == std::string_view::npos) {
            i = html.size();  // niezamknięty znacznik: reszta wejścia nie jest tekstem
            text_start = i;
            break;
        }
        const bool self_closing = close > i && html[close - 1] == '/';
        i = close + 1;
        text_start = i;
        if (!end_tag && drops_content(name)) {
            if (name == "plaintext") {
                i = html.size();
            } else {
                const std::size_t end = find_end_tag(html, i, name);
                i = end == std::string_view::npos ? html.size() : end;
                if (end != std::string_view::npos) {
                    const std::size_t gt = tag_end(html, end + 2);
                    i = gt == std::string_view::npos ? html.size() : gt + 1;
                }
            }
            text_start = i;
            continue;
        }
        handle_tag(out, name, end_tag, self_closing);
    }
    flush_text(html.size());
    return out.finish();
}

std::vector<DescriptionKey> find_keys(std::string_view text) {
    constexpr std::string_view kPrefix = "product_";
    std::vector<DescriptionKey> out;
    for (std::size_t at = text.find(kPrefix); at != std::string_view::npos; at = text.find(kPrefix, at + 1)) {
        std::string_view rest = text.substr(at + kPrefix.size());
        DescriptionRef ref;
        if (rest.starts_with("description_")) {
            rest.remove_prefix(12);
        } else if (rest.starts_with("feature_")) {
            ref.feature = true;
            rest.remove_prefix(8);
        } else {
            continue;
        }
        const auto digits = static_cast<std::size_t>(
            std::ranges::find_if(rest, [](char c) { return c < '0' || c > '9'; }) - rest.begin());
        if (digits == 0) {
            continue;
        }
        ref.product_id = std::string(rest.substr(0, digits));
        const std::size_t len = text.size() - at - rest.size() + digits;
        out.push_back({at, len, std::move(ref)});
        at += len - 1;
    }
    return out;
}

std::optional<DescriptionRef> find_reference(std::string_view text) {
    text = trim(text);
    auto keys = find_keys(text);
    if (keys.size() != 1 || keys[0].pos != 0 || keys[0].len != text.size() ||
        keys[0].ref.product_id.size() < 6 || keys[0].ref.product_id.size() > 12) {
        return std::nullopt;
    }
    return std::move(keys[0].ref);
}

std::optional<DescriptionRef> find_reference(const std::vector<api::DescriptionBlock>& blocks) {
    for (const api::DescriptionBlock& b : blocks) {
        std::string joined;
        for (const api::DescriptionSpan& s : b.spans) {
            joined += s.t;
        }
        if (auto ref = find_reference(joined)) {
            return ref;
        }
    }
    return std::nullopt;
}

int source_rank(api::DescriptionSource source) noexcept {
    switch (source) {
        case api::DescriptionSource::manual:
            return 0;
        case api::DescriptionSource::gog:
            return 1;
        case api::DescriptionSource::steam:
            return 2;
        case api::DescriptionSource::launchbox:
            return 3;
        case api::DescriptionSource::igdb:
            return 4;
        case api::DescriptionSource::local_file:
            return 5;
    }
    return 6;
}

}  // namespace es::srv::domain
