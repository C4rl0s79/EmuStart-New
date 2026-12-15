#include "es/cli/app/gog_script.hpp"

#include "es/cli/app/gog_inno.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cwctype>
#include <optional>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

std::unexpected<ClientError> fail(std::string message) {
    return std::unexpected(ClientError{ClientErrc::protocol, "skrypt gry: " + std::move(message)});
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool has_control(std::string_view s) {
    return std::ranges::any_of(s, [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

fs::path script_path(std::string_view s) {
    std::string t(s);
    std::ranges::replace(t, '/', '\\');
    return common::path_of(t).lexically_normal();
}

std::string text_of(const json::object& o, std::string_view key) {
    const auto* v = o.if_contains(key);
    if (v == nullptr) {
        return {};
    }
    if (v->is_string()) {
        return std::string(v->as_string());
    }
    if (v->is_int64()) {
        return std::to_string(v->as_int64());
    }
    if (v->is_bool()) {
        return v->as_bool() ? "true" : "false";
    }
    return {};
}

bool is_guid(std::string_view inner) {
    const auto hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    if (inner.size() == 32) {
        return std::ranges::all_of(inner, hex);
    }
    if (inner.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < inner.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? inner[i] != '-' : !hex(inner[i])) {
            return false;
        }
    }
    return true;
}

// Symbole skryptów GOG (nazwy jak w Inno Setup) → wartości tego komputera; `{{` = dosłowny nawias, GUID
// zostaje. Nieznany symbol albo brak folderu → nullopt.
std::optional<std::string> expand(std::string_view s, const ScriptFolders& f, const std::string& pid,
                                  int nest = 0) {
    const auto folder = [](const fs::path& p) -> std::optional<std::string> {
        return p.empty() ? std::nullopt : std::optional<std::string>(common::utf8_of(p));
    };
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '}') {
            if (i + 1 < s.size() && s[i + 1] == '}') {
                ++i;
            }
            out += '}';
            continue;
        }
        if (s[i] != '{') {
            out += s[i];
            continue;
        }
        if (i + 1 < s.size() && s[i + 1] == '{') {
            out += '{';
            ++i;
            continue;
        }
        // Koniec symbolu z zagnieżdżeniem: `{drive:{app}}`.
        std::size_t end = i + 1;
        for (int depth = 1; end < s.size(); ++end) {
            depth += s[end] == '{' ? 1 : (s[end] == '}' ? -1 : 0);
            if (depth == 0) {
                break;
            }
        }
        if (end >= s.size()) {
            return std::nullopt;
        }
        const std::string_view inner = s.substr(i + 1, end - i - 1);
        const std::string name = lower(inner);
        std::optional<std::string> v;
        if (name == "app") {
            v = folder(f.app);
        } else if (name == "supportdir") {
            v = f.app.empty() ? std::nullopt : folder(f.support());
        } else if (name == "productid") {
            v = pid;
        } else if (name == "userdocs" || name == "documents") {
            v = folder(f.documents);
        } else if (name == "commondocs") {
            v = folder(f.public_documents);
        } else if (name == "userappdata") {
            v = folder(f.app_data);
        } else if (name == "localappdata") {
            v = folder(f.local_app_data);
        } else if (name == "commonappdata") {
            v = folder(f.program_data);
        } else if (name == "userprofile") {
            v = folder(f.profile);
        } else if (name == "username" && !f.user_name.empty()) {
            v = f.user_name;
        } else if (name.starts_with("drive:")) {
            // Zagnieżdżenie ograniczone: plik skryptu nie przepełni stosu (5c-35e).
            const auto arg = nest < 8 ? expand(inner.substr(6), f, pid, nest + 1) : std::nullopt;
            v = !arg ? std::nullopt
                     : std::optional<std::string>(arg->size() >= 2 && (*arg)[1] == ':' ? arg->substr(0, 2)
                                                                                       : "");
        } else if (is_guid(inner)) {
            v = "{" + std::string(inner) + "}";
        }
        if (!v) {
            return std::nullopt;
        }
        out += *v;
        i = end;
    }
    return out;
}

std::optional<std::uint32_t> parse_dword(std::string_view s) {
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && s.back() == ' ') {
        s.remove_suffix(1);
    }
    if (s.empty()) {
        return 0;
    }
    int base = 10;
    if (s.front() == '$') {
        s.remove_prefix(1);
        base = 16;
    } else if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s.remove_prefix(2);
        base = 16;
    }
    std::uint64_t v = 0;
    const auto [ptr, ec] =
        std::from_chars(s.data(), s.data() + s.size(), v, base);                 // NOLINT(*-pointer-arith*)
    if (ec != std::errc{} || ptr != s.data() + s.size() || v > 0xFFFFFFFFULL) {  // NOLINT(*-pointer-arith*)
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(v);
}

std::optional<std::string> base64(std::string_view s) {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    while (!s.empty() && (s.back() == '=' || s.back() == ' ')) {
        s.remove_suffix(1);
    }
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : s) {
        const std::size_t v = kAlphabet.find(c);
        if (v == std::string_view::npos) {
            return std::nullopt;
        }
        acc = (acc << 6U) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((acc >> static_cast<unsigned>(bits)) & 0xFFU);
        }
    }
    return out;
}

std::set<std::string> conditions_of(const json::object& act, const json::object& install,
                                    const json::object& args) {
    std::set<std::string> out;
    for (const json::object* o : {&act, &install, &args}) {
        const auto* c = o->if_contains("conditions");
        if (c == nullptr) {
            continue;
        }
        if (c->is_string()) {
            out.insert(lower(c->as_string()));
        } else if (c->is_array()) {
            for (const auto& x : c->as_array()) {
                if (x.is_string()) {
                    out.insert(lower(x.as_string()));
                }
            }
        }
    }
    return out;
}

// Akcja dla języka instalacji: brak `languages`, `*`, ten sam kod albo sam język bez regionu (`en` =
// `en-US`).
bool for_language(const json::object& act, const std::string& language) {
    const auto* l = act.if_contains("languages");
    if (l == nullptr || !l->is_array() || l->as_array().empty()) {
        return true;
    }
    const std::string want = lower(language.empty() ? std::string("en") : language);
    const std::string want_base = want.substr(0, want.find('-'));
    return std::ranges::any_of(l->as_array(), [&](const json::value& v) {
        if (!v.is_string()) {
            return false;
        }
        const std::string got = lower(v.as_string());
        return got == "*" || got == want || got == want_base || got.substr(0, got.find('-')) == want;
    });
}

bool contains_ci(std::string_view hay, std::string_view needle) {
    return lower(hay).find(lower(needle)) != std::string::npos;
}

// `setRegistry` → wpis albo krok pominięty (wpis deinstalatora, funkcja instalatora, drzewo systemowe).
ClientResult<ScriptStep> registry_step(const json::object& a, const ScriptFolders& f,
                                       const std::string& pid) {
    ScriptStep st;
    st.kind = ScriptStep::Kind::registry;
    const std::string root = lower(text_of(a, "root"));
    if (root == "hkey_current_user" || root == "hkcu") {
        st.reg.hive = RegHive::hkcu;
    } else if (root == "hkey_local_machine" || root == "hklm") {
        st.reg.hive = RegHive::hklm;
    } else {
        return fail("setRegistry: nieobsługiwana gałąź " + text_of(a, "root"));
    }
    const std::string raw_data = text_of(a, "valueData");
    if (contains_ci(raw_data, "{uninstallexe}") || contains_ci(raw_data, "{code:")) {
        return ScriptStep{.kind = ScriptStep::Kind::skipped,
                          .note = "setRegistry: funkcja instalatora w wartości"};
    }
    const auto sub = expand(text_of(a, "subkey"), f, pid);
    if (!sub) {
        return fail("setRegistry: nieznany symbol w kluczu " + text_of(a, "subkey"));
    }
    std::string key = *sub;
    std::ranges::replace(key, '/', '\\');
    while (!key.empty() && key.front() == '\\') {
        key.erase(0, 1);
    }
    while (!key.empty() && key.back() == '\\') {
        key.pop_back();
    }
    if (contains_ci(key, "\\Windows\\CurrentVersion\\Uninstall\\")) {
        return ScriptStep{.kind = ScriptStep::Kind::skipped, .note = "setRegistry: wpis deinstalatora"};
    }
    constexpr std::string_view kWow = "software\\wow6432node\\";
    if (lower(key).starts_with(kWow)) {
        key = "Software\\" + key.substr(kWow.size());
        st.reg.wow64 = st.reg.hive == RegHive::hklm;
    }
    if (!lower(key).starts_with("software\\") || key.size() > 240 || has_control(key)) {
        return fail("setRegistry: klucz poza Software\\…: " + key);
    }
    if (!allowed_subkey(key)) {
        return ScriptStep{.kind = ScriptStep::Kind::skipped, .note = "setRegistry: klucz systemowy " + key};
    }
    st.reg.subkey = key;
    const auto name = expand(text_of(a, "valueName"), f, pid);
    if (!name || name->size() > 255 || has_control(*name)) {
        return fail("setRegistry: zła nazwa wartości " + text_of(a, "valueName"));
    }
    st.reg.name = *name;
    const auto data = expand(raw_data, f, pid);
    if (!data) {
        return fail("setRegistry: nieznany symbol w wartości " + raw_data);
    }
    const std::string type = lower(text_of(a, "valueType").empty() ? "string" : text_of(a, "valueType"));
    if (type == "string") {
        st.reg.type = RegType::sz;
        st.reg.data = *data;
    } else if (type == "expandstring") {
        st.reg.type = RegType::expand_sz;
        st.reg.data = *data;
    } else if (type == "dword") {
        const auto v = parse_dword(*data);
        if (!v) {
            return fail("setRegistry: zła wartość dword " + *data);
        }
        st.reg.type = RegType::dword;
        st.reg.data = std::to_string(*v);
    } else if (type == "binary") {
        auto bytes = base64(*data);
        if (!bytes) {
            return fail("setRegistry: zła wartość binary");
        }
        st.reg.type = RegType::binary;
        st.reg.data = std::move(*bytes);
    } else {
        return fail("setRegistry: nieobsługiwany typ " + type);
    }
    if (!check_reg_value(st.reg)) {
        return fail("setRegistry: wartość za długa albo ze znakami sterującymi");
    }
    return st;
}

// Folder, w którym skrypt wolno pisać pliki: katalog gry albo foldery użytkownika.
bool writable(const fs::path& p, const ScriptFolders& f) {
    if (path_inside(p, f.app)) {
        return true;
    }
    return std::ranges::any_of(f.user_dirs(), [&](const fs::path& d) { return path_inside(p, d); });
}

}  // namespace

bool path_inside(const fs::path& p, const fs::path& root) {
    if (root.empty() || !p.has_root_name() || !root.has_root_name()) {
        return false;
    }
    const fs::path np = p.lexically_normal();
    const fs::path nr = root.lexically_normal();
    auto pi = np.begin();
    for (auto ri = nr.begin(); ri != nr.end(); ++ri) {
        if (ri->empty()) {
            continue;  // końcowy separator
        }
        if (pi == np.end()) {
            return false;
        }
        std::wstring a = pi->wstring();
        std::wstring b = ri->wstring();
        std::ranges::transform(a, a.begin(),
                               [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        std::ranges::transform(b, b.begin(),
                               [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (a != b) {
            return false;
        }
        ++pi;
    }
    std::string rel;  // reszta pod `root`: bez `..`, nazw urządzeń, strumieni NTFS (safe_rel)
    for (; pi != np.end(); ++pi) {
        if (!pi->empty()) {
            rel += (rel.empty() ? "" : "/") + common::utf8_of(*pi);
        }
    }
    return rel.empty() || common::safe_rel(rel).has_value();
}

bool allowed_subkey(std::string_view subkey) {
    // `khronos`: warstwy Vulkan i sterowniki OpenCL = DLL ładowane do każdego procesu tych API (przegląd 5d).
    static constexpr std::array<std::string_view, 7> kDenied = {
        "microsoft", "classes", "policies", "clients", "wow6432node", "registeredapplications", "khronos"};
    const std::string key = lower(subkey);
    if (!key.starts_with("software\\") || key.size() > 240 || has_control(key)) {
        return false;
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= key.size()) {
        const std::size_t end = std::min(key.find('\\', start), key.size());
        parts.push_back(key.substr(start, end - start));
        start = end + 1;
    }
    if (parts.size() < 2 ||
        std::ranges::any_of(parts, [](const std::string& s) { return s.empty() || s == "." || s == ".."; })) {
        return false;
    }
    return std::ranges::find(kDenied, parts[1]) == kDenied.end();
}

bool check_reg_value(const RegValue& v) {
    if (check_layer_value(v)) {
        return true;
    }
    if (!allowed_subkey(v.subkey) || v.name.size() > kMaxRegText || has_control(v.name)) {
        return false;
    }
    if (v.type == RegType::sz || v.type == RegType::expand_sz) {
        return v.data.size() <= kMaxRegText && !has_control(v.data);
    }
    if (v.type == RegType::dword) {
        return parse_dword(v.data).has_value();
    }
    return v.data.size() <= kMaxRegText;
}

std::string reg_file(const std::vector<RegValue>& values, bool remove,
                     const std::vector<RegValue>& drop_keys) {
    const auto quoted = [](std::string_view s) {
        std::string out = "\"";
        for (const char c : s) {
            if (c == '\\' || c == '"') {
                out += '\\';
            }
            out += c;
        }
        return out + "\"";
    };
    const auto hex_bytes = [](std::string_view bytes) {
        std::string out;
        static constexpr std::string_view kHex = "0123456789abcdef";
        for (const unsigned char b : bytes) {
            if (!out.empty()) {
                out += ',';
            }
            out += kHex[b >> 4U];
            out += kHex[b & 0xFU];
        }
        return out;
    };
    const auto utf16le = [](std::string_view s) {
        const fs::path p = common::path_of(s);
        std::string out;
        for (const wchar_t c : p.wstring()) {
            out += static_cast<char>(static_cast<unsigned>(c) & 0xFFU);
            out += static_cast<char>((static_cast<unsigned>(c) >> 8U) & 0xFFU);
        }
        out += std::string(2, '\0');
        return out;
    };
    std::string out = "Windows Registry Editor Version 5.00\r\n";
    std::string section;
    for (const RegValue& v : values) {
        std::vector<std::string> keys;
        const std::string rest = v.subkey.substr(v.subkey.find('\\'));  // `\…` po `Software`
        if (v.hive == RegHive::hkcu) {
            keys.push_back("HKEY_CURRENT_USER\\Software" + rest);
        } else {
            // Instalator GOG jest 32-bitowy: wpisy trafiają do widoku WOW6432Node; widok natywny dla gier
            // 64-bit.
            keys.push_back("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node" + rest);
            if (!v.wow64) {
                keys.push_back("HKEY_LOCAL_MACHINE\\SOFTWARE" + rest);
            }
        }
        for (const std::string& k : keys) {
            if (k != section) {
                out += "\r\n[" + k + "]\r\n";
                section = k;
            }
            out += v.name.empty() ? std::string("@") : quoted(v.name);
            out += '=';
            if (remove) {
                out += '-';
            } else if (v.type == RegType::sz) {
                out += quoted(v.data);
            } else if (v.type == RegType::expand_sz) {
                out += "hex(2):" + hex_bytes(utf16le(v.data));
            } else if (v.type == RegType::dword) {
                char buf[9] = {};
                const auto d = parse_dword(v.data).value_or(0);
                std::to_chars(std::begin(buf), std::end(buf) - 1, d, 16);  // NOLINT(*-array-to-pointer-decay)
                std::string h(buf);                                        // NOLINT(*-array-to-pointer-decay)
                out += "dword:" + std::string(8 - h.size(), '0') + h;
            } else {
                out += "hex:" + hex_bytes(v.data);
            }
            out += "\r\n";
        }
    }
    for (const RegValue& k : drop_keys) {
        out += "\r\n[-";
        out += k.hive == RegHive::hkcu ? "HKEY_CURRENT_USER\\Software"
               : k.wow64               ? "HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node"
                                       : "HKEY_LOCAL_MACHINE\\SOFTWARE";
        out += k.subkey.substr(k.subkey.find('\\'));
        out += "]\r\n";
    }
    return out;
}

std::string gog_language_name(std::string_view code) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 22> kNames = {{
        {"en", "english"},    {"pl", "polish"},  {"de", "german"},    {"fr", "french"},
        {"es", "spanish"},    {"it", "italian"}, {"ru", "russian"},   {"pt-br", "brazilian"},
        {"pt", "portuguese"}, {"cs", "czech"},   {"hu", "hungarian"}, {"ja", "japanese"},
        {"ko", "korean"},     {"zh", "chinese"}, {"nl", "dutch"},     {"tr", "turkish"},
        {"sv", "swedish"},    {"da", "danish"},  {"fi", "finnish"},   {"no", "norwegian"},
        {"uk", "ukrainian"},  {"ar", "arabic"},
    }};
    std::string c = lower(code);
    if (c.empty()) {
        return "english";
    }
    for (const auto& [k, v] : kNames) {
        if (c == k) {
            return std::string(v);
        }
    }
    const std::string base = c.substr(0, c.find('-'));
    for (const auto& [k, v] : kNames) {
        if (base == k) {
            return std::string(v);
        }
    }
    return c;
}

std::vector<RegValue> gog_install_values(const GogInstallInfo& info) {
    const std::string sub = "Software\\GOG.com\\Games\\" + info.product_id;
    std::string app = common::utf8_of(info.app);
    while (!app.empty() && app.back() == '\\') {
        app.pop_back();
    }
    const std::string exe =
        info.exe.empty() ? std::string{} : common::utf8_of(script_path(app + "\\" + info.exe));
    const std::string work =
        info.working_dir.empty() ? app : common::utf8_of(script_path(app + "\\" + info.working_dir));
    std::string exe_file = exe.substr(exe.find_last_of('\\') + 1);
    const std::vector<std::pair<std::string, std::string>> vals = {
        {"PATH", app},
        {"EXE", exe},
        {"EXEFILE", exe.empty() ? std::string{} : exe_file},
        {"WORKINGDIR", work + "\\"},
        {"LAUNCHCOMMAND",
         exe.empty() ? std::string{} : exe + (info.arguments.empty() ? "" : " " + info.arguments)},
        {"LAUNCHPARAM", info.arguments},
        {"GAMENAME", info.title.empty() ? info.product_id : info.title},
        {"gameID", info.product_id},
        {"productID", info.product_id},
        {"LANGUAGE", gog_language_name(info.language)},
        {"INSTALLDATE", info.install_date},
        {"SAVEGAMEFOLDER", info.save_folder.empty() ? app + "\\" : common::utf8_of(info.save_folder)},
    };
    std::vector<RegValue> out;
    for (const auto& [n, v] : vals) {
        RegValue r{RegHive::hklm, sub, n, RegType::sz, v, false};
        if (check_reg_value(r)) {  // za długa ścieżka gry: wartość pominięta, gra działa i bez niej
            out.push_back(std::move(r));
        }
    }
    return out;
}

std::string ini_set(std::string_view content, std::string_view section, std::string_view key,
                    std::string_view value) {
    const std::string nl = content.find("\r\n") != std::string_view::npos || content.empty() ? "\r\n" : "\n";
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < content.size()) {
        std::size_t end = content.find('\n', start);
        if (end == std::string_view::npos) {
            end = content.size();
        }
        std::string line(content.substr(start, end - start));
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        start = end + 1;
    }
    const auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
            s.remove_prefix(1);
        }
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
            s.remove_suffix(1);
        }
        return s;
    };
    const std::string header = lower("[" + std::string(section) + "]");
    const std::string entry = std::string(key) + "=" + std::string(value);
    const auto hdr =
        std::ranges::find_if(lines, [&](const std::string& l) { return lower(trim(l)) == header; });
    if (hdr == lines.end()) {
        if (!lines.empty() && !trim(lines.back()).empty()) {
            lines.emplace_back();
        }
        lines.push_back("[" + std::string(section) + "]");
        lines.push_back(entry);
    } else {
        const auto first = hdr + 1;
        const auto end =
            std::find_if(first, lines.end(), [&](const std::string& l) { return trim(l).starts_with("["); });
        const auto hit = std::find_if(first, end, [&](const std::string& l) {
            return lower(trim(std::string_view(l).substr(0, l.find('=')))) == lower(key);
        });
        if (hit != end) {
            *hit = entry;
        } else {
            auto at = end;
            while (at != first && trim(*(at - 1)).empty()) {
                --at;
            }
            lines.insert(at, entry);
        }
    }
    std::string out;
    for (const std::string& l : lines) {
        out += l + nl;
    }
    return out;
}

namespace {

// `Execute` jak EmustartNXT `_execute`: Eksplorator gier Windows pominięty, `attrib +r` na pliku gry, inne
// programy tylko `.exe`/`.cmd`/`.bat` z katalogu gry. Nieobsługiwany program nie blokuje instalacji.
template <class Resolve>
ScriptStep plan_execute(const json::object& args, const ScriptFolders& f, const Resolve& resolve) {
    const auto trim = [](std::string_view v) {
        const auto b = v.find_first_not_of(" \t");
        return b == std::string_view::npos ? std::string{}
                                           : std::string(v.substr(b, v.find_last_not_of(" \t") - b + 1));
    };
    const std::string exe_s = text_of(args, "executable");
    std::string name = lower(exe_s);
    std::ranges::replace(name, '\\', '/');
    name = name.substr(name.rfind('/') == std::string::npos ? 0 : name.rfind('/') + 1);
    std::string arg = text_of(args, "argument");
    if (arg.empty()) {
        arg = text_of(args, "arguments");
    }
    const auto skip = [](std::string why) {
        return ScriptStep{.kind = ScriptStep::Kind::skipped, .note = std::move(why)};
    };
    if (exe_s.empty()) {
        return skip("Execute bez programu");
    }
    if (name == "gameux.cmd") {
        return skip("Execute gameux.cmd (Eksplorator gier Windows)");
    }
    const auto in_app = [&](const std::string& s) -> std::optional<fs::path> {
        if (s.find('{') == std::string::npos) {
            std::string t = s;
            std::ranges::replace(t, '/', '\\');
            const fs::path rel = common::path_of(t);
            if (rel.is_absolute()) {
                return std::nullopt;
            }
            return (f.app / rel).lexically_normal();
        }
        auto p = resolve(s);
        return p ? std::optional<fs::path>(std::move(*p)) : std::nullopt;
    };
    fs::path cwd = f.app;
    if (const std::string wd = text_of(args, "workingDir"); !wd.empty()) {
        auto w = in_app(wd);
        cwd = w && path_inside(*w, f.app) ? *w : fs::path{};
    }
    if (name == "attrib.exe" && lower(exe_s).starts_with("{sys}")) {
        // S.T.A.L.K.E.R.: `attrib +r fsgame.ltx` — plik gry tylko do odczytu.
        std::string a = trim(arg);
        if (!lower(a).starts_with("+r ") || cwd.empty()) {
            return skip("Execute attrib: " + arg);
        }
        a = trim(std::string_view(a).substr(3));
        if (a.size() >= 2 && a.front() == '"' && a.back() == '"') {
            a = a.substr(1, a.size() - 2);
        }
        const fs::path target = (cwd / common::path_of(a)).lexically_normal();
        if (a.empty() || !path_inside(target, f.app)) {
            return skip("Execute attrib: plik poza katalogiem gry");
        }
        return {.kind = ScriptStep::Kind::read_only, .target = target};
    }
    const auto exe = in_app(exe_s);
    if (name.starts_with("galaxy_") && name.ends_with(".exe")) {
        if (!exe || !path_inside(*exe, f.app)) {
            return skip("Execute " + name + ": plik poza katalogiem gry");
        }
        return {.kind = ScriptStep::Kind::galaxy, .target = *exe};
    }
    const std::string ext = exe ? lower(common::utf8_of(exe->extension())) : "";
    if (!exe || !path_inside(*exe, f.app) || (ext != ".exe" && ext != ".cmd" && ext != ".bat")) {
        return skip("Execute: program poza katalogiem gry albo nieobsługiwany: " + exe_s);
    }
    return {.kind = ScriptStep::Kind::execute,
            .source = cwd.empty() ? exe->parent_path() : cwd,
            .target = *exe,
            .value = arg,
            .admin = text_of(args, "runAsAdmin") == "true"};
}

}  // namespace

ClientResult<std::vector<ScriptStep>> plan_script(std::string_view text, const ScriptFolders& f,
                                                  const std::string& pid, const std::string& language,
                                                  const std::set<std::string>& done_once) {
    if (text.size() > kMaxScriptBytes) {
        return fail("plik większy niż 1 MiB");
    }
    boost::system::error_code ec;
    const json::value doc = json::parse(text, ec);
    if (ec || !doc.is_object()) {
        return fail("zły JSON");
    }
    const auto* actions = doc.as_object().if_contains("actions");
    if (actions == nullptr) {
        return std::vector<ScriptStep>{};
    }
    if (!actions->is_array() || actions->as_array().size() > kMaxScriptActions) {
        return fail("lista akcji nie jest tablicą albo jest za długa");
    }
    const auto resolve = [&](const std::string& s) -> ClientResult<fs::path> {
        const auto e = expand(s, f, pid);
        if (!e || e->empty()) {
            return fail("nieznany symbol w ścieżce " + s);
        }
        fs::path p = script_path(*e);
        if (!p.has_root_name() || !p.has_root_directory()) {
            return fail("ścieżka nie jest bezwzględna po rozwinięciu: " + s);
        }
        return p;
    };
    static const json::object kEmpty;
    std::vector<ScriptStep> out;
    for (const json::value& item : actions->as_array()) {
        const json::object& act = item.is_object() ? item.as_object() : kEmpty;
        const auto* ins = act.if_contains("install");
        const json::object& install = ins != nullptr && ins->is_object() ? ins->as_object() : kEmpty;
        const auto* a = install.if_contains("arguments");
        const json::object& args = a != nullptr && a->is_object() ? a->as_object() : kEmpty;
        const std::string kind = text_of(install, "action");
        if (!for_language(act, language)) {
            out.push_back({.kind = ScriptStep::Kind::skipped, .note = kind + ": dla innego języka"});
            continue;
        }
        const std::set<std::string> conds = conditions_of(act, install, args);
        if (conds.contains("onlanguagechange") || conds.contains("onversionchange")) {
            out.push_back(
                {.kind = ScriptStep::Kind::skipped, .note = kind + ": tylko przy zmianie języka lub wersji"});
            continue;
        }
        std::string once;
        if (conds.contains("onlyonce")) {
            once = crypto::to_hex(crypto::sha256(json::serialize(item)));
            if (done_once.contains(once)) {
                out.push_back(
                    {.kind = ScriptStep::Kind::skipped, .note = kind + ": już wykonane (onlyOnce)"});
                continue;
            }
        }
        const bool keep = text_of(args, "overwrite") == "false" || text_of(args, "saveGameData") == "true";
        ScriptStep st;
        if (kind == "supportData") {
            const std::string type = lower(text_of(args, "type"));
            auto dst = resolve(text_of(args, "target"));
            if (!dst) {
                return std::unexpected(std::move(dst.error()));
            }
            if (!writable(*dst, f)) {
                return fail("supportData poza katalogiem gry i folderami użytkownika: " +
                            text_of(args, "target"));
            }
            st.target = std::move(*dst);
            st.keep = keep;
            if (text_of(args, "source").empty()) {
                if (type != "folder") {
                    return fail("supportData bez źródła: " + text_of(args, "target"));
                }
                st.kind = ScriptStep::Kind::make_folder;
            } else {
                auto src = resolve(text_of(args, "source"));
                if (!src) {
                    return std::unexpected(std::move(src.error()));
                }
                if (!path_inside(*src, f.app)) {
                    return fail("supportData: źródło poza katalogiem gry: " + text_of(args, "source"));
                }
                st.kind = ScriptStep::Kind::copy;
                st.source = std::move(*src);
                st.folder = type == "folder";
            }
        } else if (kind == "setIni") {
            auto file = resolve(text_of(args, "filename"));
            if (!file) {
                return std::unexpected(std::move(file.error()));
            }
            if (!writable(*file, f)) {
                return fail("setIni poza katalogiem gry i folderami użytkownika: " +
                            text_of(args, "filename"));
            }
            const auto value = expand(text_of(args, "keyValue"), f, pid);
            if (!value) {
                return fail("setIni: nieznany symbol w wartości");
            }
            st = {.kind = ScriptStep::Kind::set_ini,
                  .target = std::move(*file),
                  .section = text_of(args, "section"),
                  .key = text_of(args, "keyName"),
                  .value = *value};
        } else if (kind == "saveToFile") {
            auto file = resolve(text_of(args, "filename"));
            if (!file) {
                return std::unexpected(std::move(file.error()));
            }
            if (!path_inside(*file, f.app)) {
                return fail("saveToFile poza katalogiem gry: " + text_of(args, "filename"));
            }
            const auto content = expand(text_of(args, "text"), f, pid);
            if (!content) {
                return fail("saveToFile: nieznany symbol w treści");
            }
            st = {.kind = ScriptStep::Kind::save_to_file, .target = std::move(*file), .value = *content};
        } else if (kind == "setRegistry") {
            auto r = registry_step(args, f, pid);
            if (!r) {
                return std::unexpected(std::move(r.error()));
            }
            st = std::move(*r);
        } else if (kind == "savePath") {
            auto p = resolve(text_of(args, "savePath"));
            st = p ? ScriptStep{.kind = ScriptStep::Kind::save_path, .target = std::move(*p)}
                   : ScriptStep{.kind = ScriptStep::Kind::skipped, .note = "savePath z nieznanym symbolem"};
        } else if (kind == "installSDB") {
            // Jak GOG Galaxy i EmustartNXT: `sdbinst` z UAC, cofany przy odinstalowaniu (GUID z akcji).
            auto file = resolve(text_of(args, "sdbFile"));
            const auto guid = sdb_guid(text_of(args, "GUID"));
            if (file && guid && path_inside(*file, f.app) &&
                lower(common::utf8_of(file->extension())) == ".sdb") {
                st = {.kind = ScriptStep::Kind::install_sdb, .target = std::move(*file), .value = *guid};
            } else {
                st = {.kind = ScriptStep::Kind::skipped,
                      .note = "installSDB: plik poza katalogiem gry, nie .sdb albo zły GUID"};
            }
        } else if (kind == "delRegistry") {
            // Jak EmustartNXT: tylko wartość (Dragon Age: `Path`); dane gracza i cały klucz pominięte.
            const auto* sg = args.if_contains("saveGameData");
            if (sg != nullptr && sg->is_bool() && sg->as_bool()) {
                st = {.kind = ScriptStep::Kind::skipped, .note = "delRegistry: dane gracza"};
            } else if (!args.contains("valueName")) {
                st = {.kind = ScriptStep::Kind::skipped,
                      .note = "delRegistry: cały klucz " + text_of(args, "subkey")};
            } else {
                json::object del = args;
                del["valueData"] = "";
                del["valueType"] = "string";
                auto r = registry_step(del, f, pid);
                if (!r) {
                    return std::unexpected(std::move(r.error()));
                }
                st = std::move(*r);
                if (st.kind == ScriptStep::Kind::registry) {
                    st.kind = ScriptStep::Kind::del_registry;
                }
            }
        } else if (kind == "Execute" || kind == "execute") {
            st = plan_execute(args, f, resolve);
        } else {
            st = {.kind = ScriptStep::Kind::skipped, .note = "akcja spoza allowlisty: " + kind};
        }
        if (st.kind != ScriptStep::Kind::skipped) {
            st.once = once;
        }
        out.push_back(std::move(st));
    }
    return out;
}

namespace {

// Warstwy zgodności spotykane w `compatibilityFlags` gier GOG (przegląd biblioteki 2026-12-15) i ich krewni.
constexpr std::array<std::string_view, 27> kLayers = {"WIN95",
                                                      "WIN98",
                                                      "WIN2000",
                                                      "WINXPSP2",
                                                      "WINXPSP3",
                                                      "VISTARTM",
                                                      "VISTASP1",
                                                      "VISTASP2",
                                                      "WIN7RTM",
                                                      "WIN8RTM",
                                                      "NT4SP5",
                                                      "WINSRV03SP1",
                                                      "WINSRV08SP1",
                                                      "HIGHDPIAWARE",
                                                      "DPIUNAWARE",
                                                      "GDIDPISCALING",
                                                      "DISABLETHEMES",
                                                      "DISABLEDWM",
                                                      "DISABLECICERO",
                                                      "16BITCOLOR",
                                                      "256COLOR",
                                                      "640X480",
                                                      "RUNASINVOKER",
                                                      "DWM8And16BitMitigation",
                                                      "Disable8And16BitD3D",
                                                      "DisableDXMaximizedWindowedMode",
                                                      "DISABLEUSERCALLBACKEXCEPTION"};

std::optional<std::string_view> known_layer(std::string_view token) {
    const std::string t = lower(std::string(token));
    for (const std::string_view k : kLayers) {
        if (lower(std::string(k)) == t) {
            return k;
        }
    }
    return std::nullopt;
}

// Flagi zgodności → {z listy (zapis z listy), pominięte (RUNASADMIN, nieznane)}.
std::pair<std::string, std::string> split_layers(std::string_view flags) {
    std::string kept;
    std::string dropped;
    std::size_t start = 0;
    while (start < flags.size()) {
        const std::size_t end = std::min(flags.find(' ', start), flags.size());
        const std::string_view tok = flags.substr(start, end - start);
        start = end + 1;
        if (tok.empty()) {
            continue;
        }
        const auto k = known_layer(tok);
        auto& to = k ? kept : dropped;  // RUNASADMIN nie ma na liście
        to += (to.empty() ? "" : " ") + std::string(k ? *k : tok);
    }
    return {kept, dropped};
}

}  // namespace

bool check_layer_value(const RegValue& v) {
    if (lower(v.subkey) != lower(std::string(kLayersKey)) || v.type != RegType::sz ||
        v.name.size() > kMaxRegText || has_control(v.name)) {
        return false;
    }
    const fs::path exe = common::path_of(v.name);
    if (!exe.is_absolute() || lower(common::utf8_of(exe.extension())) != ".exe" || v.data.empty()) {
        return false;
    }
    std::size_t start = 0;
    while (start < v.data.size()) {
        const std::size_t end = std::min(v.data.find(' ', start), v.data.size());
        const auto k = known_layer(std::string_view(v.data).substr(start, end - start));
        if (!k || *k != std::string_view(v.data).substr(start, end - start)) {
            return false;  // tylko flagi z listy, w zapisie z listy, rozdzielone jedną spacją
        }
        start = end + 1;
    }
    return v.data.back() != ' ';
}

std::vector<ScriptStep> compat_layer_steps(std::string_view info, const fs::path& app) {
    std::vector<ScriptStep> out;
    boost::system::error_code ec;
    const json::value parsed = json::parse(info, ec);
    const json::object* o = ec ? nullptr : parsed.if_object();
    const json::value* tasks = o != nullptr ? o->if_contains("playTasks") : nullptr;
    if (tasks == nullptr || !tasks->is_array()) {
        return out;
    }
    std::vector<std::string> seen;
    for (const json::value& t : tasks->as_array()) {
        const json::object* task = t.if_object();
        if (task == nullptr) {
            continue;
        }
        const std::string flags = text_of(*task, "compatibilityFlags");
        const std::string path = text_of(*task, "path");
        const std::string type = text_of(*task, "type");
        if (flags.empty() || (!type.empty() && type != "FileTask")) {
            continue;
        }
        const fs::path exe = (app / common::path_of(path)).lexically_normal();
        if (path.empty() || lower(common::utf8_of(exe.extension())) != ".exe" || !path_inside(exe, app)) {
            out.push_back(
                {.kind = ScriptStep::Kind::skipped, .note = "flagi zgodności: plik poza katalogiem gry"});
            continue;
        }
        const auto [kept, dropped] = split_layers(flags);
        const std::string name = common::utf8_of(fs::path(exe).make_preferred());
        if (!dropped.empty()) {
            out.push_back(
                {.kind = ScriptStep::Kind::skipped,
                 .note = "flagi zgodności pominięte (" + dropped + "): " + common::utf8_of(exe.filename())});
        }
        if (kept.empty() || std::ranges::find(seen, lower(name)) != seen.end()) {
            continue;
        }
        seen.push_back(lower(name));
        for (const RegHive hive : {RegHive::hkcu, RegHive::hklm}) {
            ScriptStep st{.kind = ScriptStep::Kind::registry};
            st.reg.hive = hive;
            st.reg.subkey = std::string(kLayersKey);
            st.reg.name = name;
            st.reg.type = RegType::sz;
            st.reg.data = kept;
            out.push_back(std::move(st));
        }
    }
    return out;
}

std::optional<std::string> sdb_guid(std::string_view text) {
    while (!text.empty() && text.front() == '{') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == '}') {
        text.remove_suffix(1);
    }
    if (text.size() != 36) {
        return std::nullopt;
    }
    std::string out = "{";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (dash ? c != '-' : !hex) {
            return std::nullopt;
        }
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out + "}";
}

std::vector<ScriptStep> galaxy_steps(const std::vector<InnoReg>& entries, const ScriptFolders& f,
                                     const std::string& pid, const std::string& language) {
    std::vector<ScriptStep> out;
    const std::string lang = gog_language_name(language);
    const auto skip = [&](std::string why) {
        out.push_back({.kind = ScriptStep::Kind::skipped, .note = "galaxy: " + std::move(why)});
    };
    for (const InnoReg& e : entries) {
        std::string langs = " " + lower(e.languages) + " ";
        std::ranges::replace(langs, '\t', ' ');
        if (langs.find_first_not_of(' ') != std::string::npos &&
            langs.find(" " + lang + " ") == std::string::npos) {
            continue;  // wpis dla innego języka
        }
        std::string check = lower(e.check);
        check.erase(0, check.find_first_not_of(' '));
        check.erase(check.find_last_not_of(' ') + 1);
        const std::string key = lower(e.subkey);
        if (check == "is32bit" || (!check.empty() && check != "is64bit") || !e.tasks.empty() ||
            (e.type != "string" && e.type != "expandstring" && e.type != "dword" && e.type != "binary") ||
            key.find("\\gog.com\\") != std::string::npos ||
            key.find("\\windows\\currentversion\\uninstall\\") != std::string::npos) {
            continue;  // Windows 32-bit / inny warunek Inno, zadanie instalatora, sam klucz, GOG.com,
                       // deinstalator
        }
        const bool hkcu = e.root == "HKCU";
        if (!hkcu && e.root != "HKLM") {
            skip("gałąź " + e.root);
            continue;
        }
        if (key == lower(std::string(kLayersKey))) {
            const auto name = expand(e.name, f, pid);
            const fs::path exe = name ? common::path_of(*name).lexically_normal() : fs::path{};
            if (!name || !path_inside(exe, f.app)) {
                skip("flagi zgodności poza katalogiem gry: " + e.name);
                continue;
            }
            const auto [kept, dropped] = split_layers(e.data);
            if (!dropped.empty()) {
                skip("flagi zgodności pominięte (" + dropped + "): " + common::utf8_of(exe.filename()));
            }
            if (!kept.empty()) {
                ScriptStep st{.kind = ScriptStep::Kind::registry};
                st.reg = {.hive = hkcu ? RegHive::hkcu : RegHive::hklm,
                          .subkey = std::string(kLayersKey),
                          .name = common::utf8_of(fs::path(exe).make_preferred()),
                          .type = RegType::sz,
                          .data = kept};
                // Zły wpis (np. nie `.exe`) pominięty tu, a nie odrzucony z całym pakietem HKLM w es-elevate.
                if (!check_reg_value(st.reg)) {
                    skip("flagi zgodności spoza allowlisty: " + st.reg.name);
                    continue;
                }
                out.push_back(std::move(st));
            }
            continue;
        }
        std::string data = e.data;
        if (e.type == "binary") {  // `setRegistry` zapisuje binary w base64
            static constexpr std::string_view kB64 =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string b;
            for (std::size_t i = 0; i < e.data.size(); i += 3) {
                std::uint32_t n = static_cast<unsigned char>(e.data[i]) << 16U;
                n |= i + 1 < e.data.size() ? static_cast<unsigned char>(e.data[i + 1]) << 8U : 0U;
                n |= i + 2 < e.data.size() ? static_cast<unsigned char>(e.data[i + 2]) : 0U;
                const std::size_t rest = e.data.size() - i;
                b += kB64[(n >> 18U) & 63U];
                b += kB64[(n >> 12U) & 63U];
                b += rest > 1 ? kB64[(n >> 6U) & 63U] : '=';
                b += rest > 2 ? kB64[n & 63U] : '=';
            }
            data = b;
        }
        const json::object a{{"root", e.root},
                             {"subkey", e.subkey},
                             {"valueName", e.name},
                             {"valueData", data},
                             {"valueType", e.type}};
        auto st = registry_step(a, f, pid);
        if (!st) {
            skip(st.error().message);
            continue;
        }
        out.push_back(std::move(*st));
    }
    return out;
}

}  // namespace es::cli::app
