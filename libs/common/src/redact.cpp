#include "es/common/redact.hpp"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace es::common {

namespace {

constexpr std::size_t kMaxAuthorityScan = 4096;

bool is_lower(char c) noexcept {
    return c >= 'a' && c <= 'z';
}

bool is_upper(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool is_alnum(char c) noexcept {
    return is_lower(c) || is_upper(c) || is_digit(c);
}

// Znak, od którego może zaczynać się identyfikator: także wiodący `-` (flagi `--password`).
bool is_ident_start(char c) noexcept {
    return is_alnum(c) || c == '_' || c == '-';
}

bool is_ident_char(char c) noexcept {
    return is_alnum(c) || c == '_' || c == '-' || c == '.';
}

bool is_space(char c) noexcept {
    return c == ' ' || c == '\t';
}

bool is_token_char(char c) noexcept {
    return is_alnum(c) || c == '_' || c == '-' || c == '.' || c == '~' || c == '+' || c == '/' || c == '=';
}

char to_lower(char c) noexcept {
    return is_upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = to_lower(c);
    }
    return out;
}

// Dzieli identyfikator na słowa (małe litery) po `_`, `-`, `.` i granicach camelCase: accessToken -> access,
// token; APIKey -> api, key.
std::vector<std::string> split_words(std::string_view id) {
    std::vector<std::string> words;
    std::string cur;
    const auto flush = [&] {
        if (!cur.empty()) {
            words.push_back(std::move(cur));
            cur.clear();
        }
    };
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        if (c == '_' || c == '-' || c == '.') {
            flush();
            continue;
        }
        if (is_upper(c) && !cur.empty()) {
            const char prev = id[i - 1];
            const bool next_lower = i + 1 < id.size() && is_lower(id[i + 1]);
            if (is_lower(prev) || is_digit(prev) || (is_upper(prev) && next_lower)) {
                flush();
            }
        }
        cur.push_back(to_lower(c));
    }
    flush();
    return words;
}

enum class KeyClass {
    none,
    weak,      // krótkie, częste nazwy (code, key): tylko `=` albo klucz w cudzysłowie (JSON)
    strong,    // jednoznaczne nazwy sekretów: `=` albo `:`
    password,  // jak strong, ale wartość obejmuje spacje (do `&` lub końca wiersza)
    header,    // nagłówek HTTP z sekretem: wartość do końca wiersza
};

bool one_of(std::string_view s, std::initializer_list<std::string_view> options) noexcept {
    for (const auto o : options) {
        if (s == o) {
            return true;
        }
    }
    return false;
}

bool is_password_word(std::string_view w) noexcept {
    return one_of(w, {"password", "passwd", "pwd", "secret", "pass", "passphrase"});
}

KeyClass classify_key(std::string_view raw_id) {
    std::string_view id = raw_id;
    while (!id.empty() && id.front() == '-') {
        id.remove_prefix(1);
    }
    if (id.empty()) {
        return KeyClass::none;
    }
    const std::string low = lower(id);
    if (one_of(low, {"authorization", "proxy-authorization", "cookie", "set-cookie", "x-api-key",
                     "x-auth-token", "x-amz-security-token"})) {
        return KeyClass::header;
    }
    const std::vector<std::string> words = split_words(id);
    if (words.empty()) {
        return KeyClass::none;
    }
    const std::string& last = words.back();
    if (words.size() == 1) {
        if (is_password_word(last)) {
            return KeyClass::password;
        }
        if (one_of(last, {"token",      "signature",   "hdnea",        "session",      "credential",
                          "apikey",     "accesstoken", "refreshtoken", "idtoken",      "devicetoken",
                          "authtoken",  "bearertoken", "apitoken",     "sessiontoken", "secretkey",
                          "privatekey", "accesskey",   "authkey",      "enrollcode",   "securelink"})) {
            return KeyClass::strong;
        }
        if (one_of(last, {"clientsecret", "pollsecret", "appsecret"})) {
            return KeyClass::password;
        }
        if (one_of(last, {"code", "key", "sig"})) {
            return KeyClass::weak;
        }
        return KeyClass::none;
    }
    const std::string& before = words[words.size() - 2];
    if (is_password_word(last)) {
        return KeyClass::password;
    }
    if (one_of(last, {"token", "signature", "credential", "key"})) {
        return KeyClass::strong;
    }
    if ((last == "link" && before == "secure") || (last == "code" && before == "enroll")) {
        return KeyClass::strong;
    }
    return KeyClass::none;
}

// Koniec wartości nieujętej w cudzysłów, zaczynającej się w `pos`.
std::size_t unquoted_value_end(std::string_view line, std::size_t pos, KeyClass cls) noexcept {
    std::size_t i = pos;
    if (cls == KeyClass::header) {
        return line.size();
    }
    while (i < line.size()) {
        const char c = line[i];
        if (c == '&' || c == '"' || c == '\'') {
            break;
        }
        if (c == '\\' && i + 1 < line.size() && line[i + 1] == '"') {
            break;  // koniec wartości w JSON-ie zapisanym w łańcuchu
        }
        if (cls != KeyClass::password && (is_space(c) || c == ',' || c == ';' || c == ')' || c == ']' ||
                                          c == '}' || c == '>' || c == '#')) {
            break;
        }
        ++i;
    }
    return i;
}

// Koniec wartości w cudzysłowie: `pos` wskazuje pierwszy znak po otwierającym cudzysłowie.
std::size_t quoted_value_end(std::string_view line, std::size_t pos, char quote, bool escaped) noexcept {
    std::size_t i = pos;
    if (escaped) {  // \"wartość\" w JSON-ie wewnątrz łańcucha
        while (i + 1 < line.size() && !(line[i] == '\\' && line[i + 1] == quote)) {
            ++i;
        }
        return (i + 1 < line.size()) ? i : line.size();
    }
    while (i < line.size() && line[i] != quote) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            ++i;
        }
        ++i;
    }
    return i;  // wskazuje zamykający cudzysłów albo koniec wiersza
}

// Hasło w adresie: `schemat://użytkownik:hasło@host`. `i` wskazuje pierwszy znak po `://`. Hasło może
// zawierać `@` i `/`, więc granicą jest OSTATNI `@` w obrębie tokenu (do białego znaku, cudzysłowu lub
// nawiasu kątowego). Zwraca true i dopisuje wynik, gdy zredagowano hasło; ustawia `i` na ostatni `@`.
bool redact_url_password(std::string_view line, std::size_t& i, std::string& out) {
    std::size_t end = i;
    std::size_t last_at = std::string_view::npos;
    const std::size_t limit = std::min(line.size(), i + kMaxAuthorityScan);
    while (end < limit) {
        const char c = line[end];
        if (c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '<' || c == '>') {
            break;
        }
        if (c == '@') {
            last_at = end;
        }
        ++end;
    }
    if (last_at == std::string_view::npos) {
        return false;
    }
    const std::size_t colon = line.substr(i, last_at - i).find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    out.append(line.substr(i, colon + 1));
    out.append(kRedactedMarker);
    i = last_at;
    return true;
}

// Klucz PEM: `-----BEGIN ... PRIVATE KEY-----`. Zwraca pozycję `-----BEGIN` albo npos.
std::size_t find_pem_begin(std::string_view line) noexcept {
    std::size_t pos = 0;
    while ((pos = line.find("-----BEGIN ", pos)) != std::string_view::npos) {
        const std::size_t close = line.find("-----", pos + 11);
        if (close != std::string_view::npos &&
            line.substr(pos, close - pos).find("PRIVATE KEY") != std::string_view::npos) {
            return pos;
        }
        pos += 11;
    }
    return std::string_view::npos;
}

struct State {
    bool in_pem = false;
};

void redact_line(std::string_view line, std::string& out, State& st) {
    std::size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];

        if (c == '-' && line.substr(i, 5) == "-----") {
            const std::size_t begin = find_pem_begin(line.substr(i));
            if (begin == 0) {
                out.append(kRedactedMarker);
                const std::size_t endpos = line.find("-----END ", i);
                if (endpos == std::string_view::npos) {
                    st.in_pem = true;
                    return;
                }
                const std::size_t close = line.find("-----", endpos + 9);
                i = (close == std::string_view::npos) ? line.size() : close + 5;
                continue;
            }
        }

        if (c == ':' && line.substr(i, 3) == "://") {
            out.append("://");
            i += 3;
            redact_url_password(line, i, out);
            continue;
        }

        if (!is_ident_start(c) || (i > 0 && is_ident_char(line[i - 1]))) {
            out.push_back(c);
            ++i;
            continue;
        }

        std::size_t j = i;
        while (j < line.size() && is_ident_char(line[j])) {
            ++j;
        }
        const std::string_view id = line.substr(i, j - i);

        // Tokeny w formacie esa_… / esd_… (access_token, device_token), niezależnie od kontekstu.
        if ((id.starts_with("esa_") || id.starts_with("esd_")) && id.size() >= 4 + 16) {
            out.append(kRedactedMarker);
            i = j;
            continue;
        }

        // `Bearer <token>` i `Basic <token>` (spacja albo tabulator).
        const std::string idl = lower(id);
        if ((idl == "bearer" || idl == "basic") && j < line.size() && is_space(line[j])) {
            std::size_t k = j;
            while (k < line.size() && is_space(line[k])) {
                ++k;
            }
            const std::size_t token_start = k;
            while (k < line.size() && is_token_char(line[k])) {
                ++k;
            }
            if (k - token_start >= 8) {
                out.append(line.substr(i, token_start - i));
                out.append(kRedactedMarker);
                i = k;
                continue;
            }
        }

        const KeyClass cls = classify_key(id);
        if (cls == KeyClass::none) {
            out.append(id);
            i = j;
            continue;
        }

        // Klucz w cudzysłowie (JSON), także zapisany w łańcuchu: \"klucz\":\"wartość\".
        const bool quoted_key = i > 0 && (line[i - 1] == '"' || line[i - 1] == '\'');
        std::size_t k = j;
        if (quoted_key) {
            if (k < line.size() && line[k] == line[i - 1]) {
                ++k;
            } else if (k + 1 < line.size() && line[k] == '\\' && line[k + 1] == line[i - 1]) {
                k += 2;
            }
        }
        std::size_t after_key = k;
        while (after_key < line.size() && is_space(line[after_key])) {
            ++after_key;
        }
        const bool eq = after_key < line.size() && line[after_key] == '=';
        const bool colon = after_key < line.size() && line[after_key] == ':' &&
                           !(after_key + 2 < line.size() && line.substr(after_key, 3) == "://");
        const bool applies = (eq && (cls != KeyClass::header)) ||
                             (colon && (quoted_key || cls == KeyClass::strong || cls == KeyClass::password ||
                                        cls == KeyClass::header));

        if (!applies) {
            // Flaga wiersza poleceń: `--password hunter2` (wartość po spacji).
            if (id.starts_with("--") && (cls == KeyClass::strong || cls == KeyClass::password) &&
                j < line.size() && is_space(line[j])) {
                std::size_t v = j;
                while (v < line.size() && is_space(line[v])) {
                    ++v;
                }
                if (v < line.size() && line[v] != '-') {
                    out.append(line.substr(i, v - i));
                    std::size_t end = v;
                    if (line[v] == '"' || line[v] == '\'') {
                        end = quoted_value_end(line, v + 1, line[v], false);
                        out.push_back(line[v]);
                        out.append(kRedactedMarker);
                        i = end;
                        continue;
                    }
                    if (line.substr(v).starts_with(kRedactedMarker)) {
                        out.append(kRedactedMarker);
                        i = v + kRedactedMarker.size();
                        continue;
                    }
                    while (end < line.size() && !is_space(line[end])) {
                        ++end;
                    }
                    out.append(kRedactedMarker);
                    i = end;
                    continue;
                }
            }
            out.append(id);
            i = j;
            continue;
        }

        // Kopiujemy klucz wraz z separatorem i redagujemy wartość.
        std::size_t v = after_key + 1;
        while (v < line.size() && is_space(line[v])) {
            ++v;
        }
        out.append(line.substr(i, v - i));
        bool escaped = false;
        if (v + 1 < line.size() && line[v] == '\\' && (line[v + 1] == '"' || line[v + 1] == '\'')) {
            out.push_back('\\');
            ++v;
            escaped = true;
        }
        if (v < line.size() && (line[v] == '"' || line[v] == '\'')) {
            const char quote = line[v];
            const std::size_t end = quoted_value_end(line, v + 1, quote, escaped);
            out.push_back(quote);
            if (end > v + 1) {
                out.append(kRedactedMarker);
            }
            i = end;  // zamykający cudzysłów zostanie skopiowany w następnym obrocie pętli
            continue;
        }
        if (line.substr(v).starts_with(kRedactedMarker)) {
            // Wartość już zredagowana (ponowne wywołanie `redact` na wyniku): zostaje bez zmian.
            out.append(kRedactedMarker);
            i = v + kRedactedMarker.size();
            continue;
        }
        const std::size_t end = unquoted_value_end(line, v, cls);
        if (end > v) {
            out.append(kRedactedMarker);
        }
        i = end;
    }
}

}  // namespace

std::string redact(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    State st;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = pos;
        while (end < text.size() && text[end] != '\n' && text[end] != '\r') {
            ++end;
        }
        const std::string_view line = text.substr(pos, end - pos);
        std::string_view eol;
        if (end < text.size()) {
            eol = (text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n') ? text.substr(end, 2)
                                                                                        : text.substr(end, 1);
        }

        if (st.in_pem) {
            // Wnętrze bloku klucza prywatnego: nic nie trafia do wyniku do wiersza z `-----END`.
            if (line.find("-----END ") != std::string_view::npos) {
                st.in_pem = false;
                out.append(eol);
            }
        } else {
            redact_line(line, out, st);
            out.append(eol);
        }
        if (end >= text.size()) {
            break;
        }
        pos = end + eol.size();
    }
    return out;
}

}  // namespace es::common
