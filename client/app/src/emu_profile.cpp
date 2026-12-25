#include "es/cli/app/emu_profile.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <span>
#include <vector>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

constexpr DWORD kMaxFile = 1U << 20U;

// `path` względem folderu ustawień: plik, folder (na końcu `/`) albo `*` w nazwie. `local` = wzorzec
// `Sekcja|Klucz` (bez sekcji: `Klucz`) wartości, które należą do komputera. Numer wersji ustawień wędruje
// razem z nimi: bez niego emulator na nowym komputerze wyzerowałby cały plik.
struct Rule {
    std::string_view path;
    const char* local = "";
};
struct Family {
    std::string_view name;
    std::string_view base;
    std::span<const Rule> rules;
};

constexpr const char* kDevice = "(.*\\|)?.*(adapter|device|backend|driver).*";

constexpr std::array kRetroArch{
    Rule{"retroarch.cfg",
         ".*(_directory|_path|_dir|_plugin)|(?!menu_).*_driver|video_adapter_index|video_monitor_index|"
         "audio_device|microphone_device|video_filter|cheevos_.*|netplay_.*|network_.*|stdin_.*"},
    Rule{"config/"}, Rule{"retroarch-core-options.cfg"}};
constexpr std::array kDuckStation{
    Rule{
        "settings.ini",
        "(Folders|BIOS|GameList|UI|GameListTableView|AutoUpdater)\\|.*|MemoryCards\\|Directory|GPU\\|Adapter|"
        "Audio\\|(Backend|Driver|OutputDevice)|"
        "Cheevos\\|(Enabled|Username|Token|LoginTimestamp|ChallengeMode)"},
    Rule{"gamesettings/"}, Rule{"inputprofiles/"}};
constexpr std::array kPcsx2{
    Rule{"inis/PCSX2.ini",
         "(Folders|Filenames|GameList|GameListTableView|AutoUpdater)\\|.*|UI\\|(?!SettingsVersion$).*|"
         "EmuCore/GS\\|Adapter|"
         "SPU2/Output\\|(Backend|Driver|DeviceName|OutputModule)|"
         "Achievements\\|(.*SoundName|Enabled|Username|Token|LoginTimestamp|ChallengeMode)"},
    Rule{"gamesettings/"}, Rule{"inputprofiles/"}};
constexpr std::array kDolphin{
    Rule{"Config/Dolphin.ini",
         "General\\|(ISOPath\\d+|ISOPaths|RecursiveISOPaths|.*Path|WirelessMac)|"
         "Core\\|(GFXBackend|.*Path.*|.*Override)|DSP\\|Backend|"
         "Display\\|(Fullscreen|FullscreenDisplayRes|RenderToMain|RenderWindow.*)|"
         "(Analytics|AutoUpdate|SDL_Hints)\\|.*"},
    Rule{"Config/GFX.ini", "Hardware\\|Adapter"},
    Rule{"Config/RetroAchievements.ini", "Achievements\\|(Enabled|Username|ApiToken)"},
    Rule{"Config/GCPadNew.ini"},
    Rule{"Config/WiimoteNew.ini"},
    Rule{"Config/GCKeyNew.ini"},
    Rule{"Config/Hotkeys.ini"},
    Rule{"Config/GBA.ini"},
    Rule{"Config/FreeLook.ini"},
    Rule{"Config/FreeLookController.ini"},
    Rule{"Config/TimePlayed.ini"},
    Rule{"Config/Profiles/"},
    Rule{"Config/GraphicMods/"},
    Rule{"GameSettings/"}};
constexpr std::array kPpsspp{
    Rule{"ppsspp.ini",
         "General\\|(CurrentDirectory|Window.*|.*Remote.*|.*ScrollPosition|FirstRun|RunCount|TopMost|"
         "ShowMenuBar)|Graphics\\|(GraphicsBackend|DisabledGraphicsBackends|VulkanDevice|D3D11Device|"
         "CameraDevice|FullScreen|FullScreenMulti|DisplayRefreshRate)|Sound\\|(AudioDevice|AutoAudioDevice)|"
         "SystemParam\\|MacAddress|Achievements\\|AchievementsUserName|(Recent|Upgrade|Debugger)\\|.*"},
    Rule{"controls.ini"}, Rule{"*_ppsspp.ini"}};
constexpr std::array kRpcs3{Rule{"config.yml",
                                 "Video/Vulkan\\|Adapter|Audio\\|(Audio Device|Microphone Devices)|"
                                 "Input/Output\\|(Camera ID|SDL Camera ID)|Miscellaneous\\|GDB Server"},
                            Rule{"custom_configs/"}, Rule{"input_configs/"}};
constexpr std::array kVita3k{Rule{"config.yml", "pref-path|gpu-idx|custom-driver-name"}};
// Bez sprawdzonej listy wartości: sam plik ustawień i reguła ogólna.
constexpr std::array kAres{Rule{"settings.bml", kDevice}};
constexpr std::array kFlycast{Rule{"emu.cfg", kDevice}};
constexpr std::array kMelonDs{Rule{"melonDS.toml", kDevice}};
constexpr std::array kMgba{Rule{"config.ini", kDevice}};
constexpr std::array kSnes9x{Rule{"snes9x.conf", kDevice}};
constexpr std::array kXemu{Rule{"xemu.toml", kDevice}};
constexpr std::array kXenia{Rule{"*.config.toml", kDevice}};

const std::array<Family, 14> kFamilies{{{"retroarch", "", kRetroArch},
                                        {"duckstation", "", kDuckStation},
                                        {"pcsx2", "", kPcsx2},
                                        {"dolphin", "User", kDolphin},
                                        {"ppsspp", "memstick/PSP/SYSTEM", kPpsspp},
                                        {"rpcs3", "config", kRpcs3},
                                        {"vita3k", "portable", kVita3k},
                                        {"ares", "", kAres},
                                        {"flycast", "", kFlycast},
                                        {"melonds", "", kMelonDs},
                                        {"mgba", "", kMgba},
                                        {"snes9x", "", kSnes9x},
                                        {"xemu", "", kXemu},
                                        {"xenia", "", kXenia}}};

const Family* family_of(std::string_view name) {
    const auto it = std::ranges::find(kFamilies, name, &Family::name);
    return it == kFamilies.end() ? nullptr : &*it;
}

std::string low(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

std::string_view trimmed(std::string_view s) {
    const auto from = s.find_first_not_of(" \t\r\"'");
    return from == std::string_view::npos ? std::string_view{}
                                          : s.substr(from, s.find_last_not_of(" \t\r\"'") - from + 1);
}

bool indented_format(std::string_view file) {  // sekcje z wcięć zamiast nagłówków `[…]`
    const std::string f = low(file);
    return f.ends_with(".yml") || f.ends_with(".yaml") || f.ends_with(".bml");
}

// Tylko formaty, które umiemy przefiltrować; inne pliki z tych folderów zostają na komputerze.
bool known_format(std::string_view file) {
    constexpr std::array<std::string_view, 6> kText{".ini", ".cfg", ".opt", ".rmp", ".toml", ".conf"};
    const std::string f = low(file);
    return indented_format(f) ||
           std::ranges::any_of(kText, [&](std::string_view e) { return f.ends_with(e); });
}

// Plik uszkodzony albo spreparowany: znaki sterujące czyta każdy emulator inaczej.
bool readable(std::string_view text) {
    if (std::ranges::count(text, '\n') > 50'000) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\r' ? i + 1 >= text.size() || text[i + 1] != '\n'
                      : (c < 0x20 && c != '\t' && c != '\n') || c == 0x7F) {
            return false;
        }
    }
    return true;
}

struct Line {
    std::string text;     // z końcem wiersza
    std::string section;  // nagłówek: sekcja, którą otwiera
    std::string key;      // pusty = nagłówek, komentarz, pusty wiersz albo dalszy ciąg wartości
    std::string value;
    bool header = false;
    bool comment = false;
    bool unclear = false;  // emulator może to odczytać inaczej niż my
};

// Dokleja dalsze wiersze tablicy TOML do wiersza z kluczem. `false` = nie da się jej pewnie odczytać.
bool whole_array(Line& line, std::string_view text, std::size_t& at) {
    int depth = 0;
    char quote = '\0';
    std::string all(line.value);
    for (std::size_t i = 0;; ++i) {
        if (i >= all.size()) {  // `\` na końcu napisu przeskakuje koniec
            if (quote != '\0' || (depth != 0 && at >= text.size())) {
                return false;
            }
            if (depth == 0) {
                break;
            }
            const std::size_t end = std::min(text.find('\n', at), text.size() - 1) + 1;
            all.append("\n").append(text.substr(at, end - at));
            line.text += text.substr(at, end - at);
            at = end;
        }
        const char c = all[i];
        if (quote != '\0') {
            if (c == '\\' && quote == '"') {
                ++i;  // `\"` nie kończy napisu
            }
            quote = c == quote ? '\0' : quote;
        } else if (const std::string_view rest = std::string_view(all).substr(i);
                   rest.starts_with("\"\"\"") || rest.starts_with("'''")) {
            return false;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '#') {
            i = std::min(all.find('\n', i), all.size()) - 1;
        } else {
            depth += c == '[' ? 1 : c == ']' ? -1 : 0;
        }
    }
    line.value = std::move(all);
    return true;
}

std::vector<Line> lines_of(const Family& family, std::string_view file, std::string_view text) {
    constexpr std::size_t kMaxSection = 256;
    std::vector<Line> out;
    const bool indented = indented_format(file);
    const bool flat = family.name == "retroarch";  // RetroArch nie zna sekcji: `[x]` nie zmienia niczego
    const bool toml = low(file).ends_with(".toml");
    std::string section;
    std::vector<std::pair<std::size_t, std::string>> parents;  // wcięcie, nazwa
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size() - 1) + 1;
        Line line{std::string(text.substr(at, end - at)), {}, {}, {}};
        std::string_view s(line.text);
        s = s.substr(0, s.find_last_not_of("\r\n") + 1);
        if (at == 0 && s.starts_with("\xEF\xBB\xBF")) {
            s.remove_prefix(3);
        }
        at = end;
        const std::size_t indent = s.find_first_not_of(" \t");
        const std::string_view body =
            indent == std::string_view::npos ? std::string_view{} : s.substr(indent);
        if (body.empty() || body.starts_with('#') || body.starts_with(';')) {
            line.section = section;
            line.comment = !body.empty();  // także `#include` RetroArcha
        } else if (indented) {
            while (!parents.empty() && parents.back().first >= indent) {
                parents.pop_back();
            }
            section.clear();
            for (const auto& [n, name] : parents) {
                section.append(section.empty() ? "" : "/").append(name);
            }
            const std::size_t colon = body.find(':');
            const std::string name(trimmed(body.substr(0, colon)));
            line.value = colon == std::string_view::npos ? "" : trimmed(body.substr(colon + 1));
            line.header = !body.starts_with('-') &&
                          (colon == std::string_view::npos ||
                           body.find_first_not_of(" \t\r", colon + 1) == std::string_view::npos);
            parents.emplace_back(indent, name.substr(0, kMaxSection));
            if (line.header) {
                section.append(section.empty() ? "" : "/").append(name);
            }
            section.resize(std::min(section.size(), kMaxSection));
            // Mapa w jednym wierszu, kotwica i typ ukrywają klucze.
            line.unclear = (body.contains('{') && line.value != "{}") || line.value.starts_with('&') ||
                           line.value.starts_with('*') || line.value.starts_with('!') ||
                           body.starts_with('?') || section.contains('\\');
            if (line.unclear) {
                parents.back().second = "\\";  // razem z nagłówkiem odpada wszystko pod nim
            }
            line.section = section;
            line.key = line.header ? "" : name;
        } else if (const bool twice = body.starts_with("[[");
                   !flat && body.front() == '[' && body.contains(twice ? "]]" : "]")) {
            const std::size_t open = twice ? 2 : 1;
            const std::size_t close = body.find(twice ? "]]" : "]");
            section = trimmed(body.substr(open, close - open)).substr(0, kMaxSection);
            if (!trimmed(body.substr(close + open)).empty()) {  // dopisek za nagłówkiem czyta każdy inaczej
                line.text = std::string(body.substr(0, close + open)) + "\n";
            }
            line.section = section;
            line.header = true;
        } else {
            const std::size_t eq = body.find('=');
            line.section = section;
            if (eq != std::string_view::npos) {
                line.key = trimmed(body.substr(0, eq));
                const std::string_view value = body.substr(eq + 1);
                const std::size_t from = value.find_first_not_of(" \t");
                if (toml && from != std::string_view::npos && value[from] == '[') {
                    line.value = value.substr(from);
                    line.unclear = !whole_array(line, text, at);
                } else {
                    line.unclear = toml && (value.contains("\"\"\"") || value.contains("'''"));
                    line.value = trimmed(value);
                }
            } else {
                line.value = body;
            }
        }
        line.unclear = line.unclear || (toml && section.contains('\\'));  // nazwa ze znakiem ucieczki
        out.push_back(std::move(line));
    }
    return out;
}

// Jedna reguła na rodzinę: plik jednej gry albo jednego rdzenia nadpisuje te same klucze co plik główny.
const std::regex& local_rule(const Family& family) {
    static const std::map<std::string_view, std::regex> kRules = [] {
        std::map<std::string_view, std::regex> out;
        for (const Family& f : kFamilies) {
            std::string all;
            for (const Rule& r : f.rules) {
                if (*r.local != '\0') {
                    all.append(all.empty() ? "" : "|").append(r.local);
                }
            }
            out.emplace(f.name, std::regex(all, std::regex::icase));
        }
        return out;
    }();
    return kRules.at(family.name);
}

// Wiersz należy do komputera: nie wychodzi z niego i nie przychodzi z serwera.
bool stays_here(const Line& line, const std::regex& local) {
    // Hasła oraz adresy, z których emulator coś pobiera.
    static const std::regex kSecret("password|passwd|token|secret|api_?key|access_key|stream_key|url",
                                    std::regex::icase | std::regex::optimize);
    if (line.comment || line.unclear) {
        return true;
    }
    // Każda ścieżka poza folder emulatora, także w środku wartości i zapisana ze znakami ucieczki.
    const auto outside = [](std::string_view s) {
        return s.contains('\\') || s.contains("..") || s.contains(":/") || s.contains("//") ||
               s.contains("<<<") || s.starts_with('/') || s.starts_with('~');
    };
    std::string_view key = line.key;
    if (key.starts_with("- ")) {  // element listy YAML
        key = trimmed(key.substr(2));
    }
    if (outside(key) || outside(line.value)) {
        return true;
    }
    if (line.key.empty()) {
        return false;
    }
    if (line.value.starts_with('{') && line.value != "{}") {
        return true;  // tabela w jednym wierszu ukrywa klucze
    }
    const std::string id = line.section.empty() ? line.key : line.section + "|" + line.key;
    if (id.size() > 128) {
        return true;
    }
    try {
        return std::regex_match(id, local) || std::regex_search(line.key, kSecret);
    } catch (const std::regex_error&) {
        return true;
    }
}

// Kopia gracza z wartościami tego komputera wstawionymi za nagłówkami ich sekcji.
std::string with_local(const Family& family, std::string_view file, const std::string& mine,
                       const std::string& here) {
    const std::regex& local = local_rule(family);
    std::vector<std::pair<std::string, std::string>> kept;  // sekcja → wiersze
    std::set<std::string> own;                              // klucze, które ustawia ten komputer
    const auto id = [](const Line& l) { return low(l.section + "|" + l.key); };
    for (const Line& l : lines_of(family, file, here)) {
        const std::string_view body = trimmed(l.text);
        const bool include = l.comment && (body.starts_with("#include") || body.starts_with("#reference"));
        if (include || (!l.key.empty() && stays_here(l, local))) {
            auto it = std::ranges::find(kept, l.section, &std::pair<std::string, std::string>::first);
            if (it == kept.end()) {
                it = kept.insert(kept.end(), {l.section, {}});
            }
            it->second.append(l.text).append(l.text.ends_with('\n') ? "" : "\n");
            if (!l.key.empty()) {
                own.insert(id(l));
            }
        }
    }
    std::string out;
    const auto put = [&](const std::string& section) {
        const auto it = std::ranges::find(kept, section, &std::pair<std::string, std::string>::first);
        if (it != kept.end()) {
            out += it->second;
            kept.erase(it);
        }
    };
    put("");
    for (const Line& l : lines_of(family, file, mine)) {
        // Plik z serwera nie ustawia wartości tego komputera ani ich nie powtarza: dwa takie same klucze
        // unieważniają cały plik TOML.
        if (stays_here(l, local) || (!l.key.empty() && own.contains(id(l)))) {
            continue;
        }
        out.append(l.text).append(l.text.ends_with('\n') ? "" : "\n");
        if (l.header) {
            put(l.section);
        }
    }
    if (!indented_format(file)) {  // w YAML brakującą sekcję emulator dopisuje sam
        for (const auto& [section, text] : kept) {
            out.append("[").append(section).append("]\n").append(text);
        }
    }
    return out;
}

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string out((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return in.bad() ? std::nullopt : std::optional(std::move(out));
}

bool linked(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool through_link(const fs::path& base, const fs::path& rel) {
    fs::path at = base;
    return std::ranges::any_of(rel, [&](const fs::path& part) { return linked(at /= part); });
}

struct SameFile {  // Windows nie rozróżnia wielkości liter
    bool operator()(const std::string& a, const std::string& b) const { return low(a) < low(b); }
};
using Contents = std::map<std::string, std::string, SameFile>;  // nazwa względna → treść

struct Found {
    Contents files;
    std::set<std::string, SameFile> skipped;  // jest, ale za duży, uszkodzony, `foreign` albo za dowiązaniem
    std::set<std::string, SameFile> foreign;  // cały, ale ze składnią, której nie umiemy pewnie odczytać
};

bool fits(const Rule& r, const std::string& file) {
    const std::string path = low(r.path);
    return path.ends_with('/')     ? file.starts_with(path)
           : path.starts_with('*') ? file.ends_with(path.substr(1)) && !file.contains('/')
                                   : file == path;
}

bool listed(const Family& family, std::string_view file) {
    const std::string f = low(file);
    return known_format(f) && std::ranges::any_of(family.rules, [&](const Rule& r) { return fits(r, f); });
}

// Pliki z listy pod `base`.
std::expected<Found, std::string> contents(const Family& family, const fs::path& base) {
    Found out;
    std::error_code ec;
    if (!fs::exists(base, ec)) {
        return ec ? std::expected<Found, std::string>(std::unexpected(ec.message())) : out;
    }
    const auto take = [&](const fs::path& file) -> bool {
        std::string name = common::utf8_of(file.lexically_relative(base));
        std::ranges::replace(name, '\\', '/');
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!listed(family, name) || GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) == 0 ||
            (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return true;
        }
        if (linked(file) || a.nFileSizeHigh != 0 || a.nFileSizeLow > kMaxFile) {
            out.skipped.insert(std::move(name));
            return true;
        }
        auto text = read_file(file);
        if (text && !readable(*text)) {
            out.skipped.insert(std::move(name));
        } else if (text && std::ranges::any_of(lines_of(family, name, *text), &Line::unclear)) {
            out.foreign.insert(name);
            out.skipped.insert(std::move(name));
        } else if (text) {
            out.files.emplace(std::move(name), std::move(*text));
        }
        return text.has_value();
    };
    const auto failed = [] { return std::unexpected(std::string("odczyt ustawień emulatora")); };
    for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        if (!take(it->path())) {
            return failed();
        }
    }
    for (const Rule& r : family.rules) {
        const fs::path rel = common::path_of(std::string(r.path));
        const fs::path at = base / rel;
        if (r.path.ends_with('/')) {
            if (!fs::is_directory(at, ec) || through_link(base, rel.parent_path())) {
                ec.clear();
                continue;
            }
            for (fs::recursive_directory_iterator it(at, ec), end; !ec && it != end; it.increment(ec)) {
                if (linked(it->path())) {
                    it.disable_recursion_pending();
                } else if (!take(it->path())) {
                    return failed();
                }
            }
        } else if (r.path.contains('/') && !take(at)) {
            return failed();
        }
    }
    if (ec) {
        return failed();
    }
    return out;
}

fs::path base_of(const Family& family, const EmuProfile& emu) {
    return family.base.empty() ? emu.emulator : emu.emulator / common::path_of(std::string(family.base));
}

fs::path seen_file(const EmuProfile& emu) {
    return emu.state / "ostatnia-gra.json";
}

std::expected<void, std::string> put_file(const fs::path& file, const std::string& text) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec || !write_atomic(file, text)) {
        return std::unexpected("zapis ustawień emulatora: " + common::utf8_of(file.filename()));
    }
    return {};
}

// Zapamiętuje, czyje ustawienia są teraz w emulatorze.
std::expected<void, std::string> remember(const Family& family, const EmuProfile& emu, const Contents& now,
                                          const std::string& account) {
    boost::json::object seen;
    for (const auto& [name, text] : now) {
        seen[name] = crypto::to_hex(crypto::sha256(portable_settings(family.name, name, text)));
    }
    return put_file(seen_file(emu),
                    boost::json::serialize(boost::json::object{{"account", account}, {"files", seen}}));
}

std::optional<boost::json::object> seen_of(const fs::path& file) {
    const auto text = read_file(file);
    boost::system::error_code ec;
    auto v = text ? boost::json::parse(*text, ec) : boost::json::value();
    const auto* o = ec ? nullptr : v.if_object();
    const auto* account = o != nullptr ? o->if_contains("account") : nullptr;
    const auto* files = o != nullptr ? o->if_contains("files") : nullptr;
    if (account == nullptr || !account->is_string() || files == nullptr || !files->is_object()) {
        return std::nullopt;
    }
    return *o;
}

// Nowy folder na pliki sprzed podmiany; zostaje 10 ostatnich.
fs::path previous_dir(const EmuProfile& emu) {
    const fs::path all = emu.state / "poprzednie";
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(all, ec), end; !ec && it != end; it.increment(ec)) {
        old.push_back(it->path());
    }
    std::ranges::sort(old);
    for (std::size_t i = 0; i + 9 < old.size(); ++i) {
        fs::remove_all(old[i], ec);
    }
    return all / std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count());
}

}  // namespace

bool has_emu_profile(std::string_view family) {
    return family_of(family) != nullptr;
}

std::string portable_settings(std::string_view family, std::string_view file, const std::string& text) {
    const Family* f = family_of(family);
    if (f == nullptr || !known_format(file) || !readable(text)) {
        return {};
    }
    const std::regex& local = local_rule(*f);
    std::string out;
    for (const Line& l : lines_of(*f, file, text)) {
        if (!stays_here(l, local)) {
            out += l.text;
        }
    }
    return out;
}

std::optional<std::string> changed_outside(const EmuProfile& emu) {
    const Family* f = family_of(emu.family);
    const auto seen = f != nullptr ? seen_of(seen_file(emu)) : std::nullopt;
    const auto now = seen ? contents(*f, base_of(*f, emu)) : Found{};
    if (!seen || !now) {
        return std::nullopt;
    }
    const auto& before = seen->at("files").get_object();
    const bool same =
        now->files.size() == before.size() && std::ranges::all_of(now->files, [&](const auto& file) {
            const auto* sha = before.if_contains(file.first);
            return sha != nullptr && sha->is_string() &&
                   sha->get_string() ==
                       crypto::to_hex(crypto::sha256(portable_settings(f->name, file.first, file.second)));
        });
    return same ? std::nullopt
                : std::optional<std::string>(std::string_view(seen->at("account").get_string()));
}

void forget_changes(const fs::path& state, const std::string& account) {
    const fs::path file = state / "ostatnia-gra.json";
    const auto seen = seen_of(file);
    if (seen && seen->at("account").get_string() == account) {
        std::error_code ec;
        fs::remove(file, ec);
    }
}

std::expected<void, std::string> load_emu_profile(const EmuProfile& emu, const fs::path& mine,
                                                  const std::string& account) {
    const Family* f = family_of(emu.family);
    if (f == nullptr) {
        return {};
    }
    const fs::path base = base_of(*f, emu);
    const auto wanted = contents(*f, mine);
    const auto here = contents(*f, base);
    if (!wanted || !here) {
        return std::unexpected(!wanted ? wanted.error() : here.error());
    }
    // Od tej chwili w emulatorze nie ma już ustawień poprzedniego gracza: przerwane wczytanie nie może
    // trafić do jego kopii.
    std::error_code ec;
    fs::remove(seen_file(emu), ec);
    if (ec) {
        return std::unexpected("zapis ustawień emulatora: " + ec.message());
    }
    const fs::path previous = previous_dir(emu);
    const auto keep = [&](const std::string& name) -> std::expected<void, std::string> {
        const fs::path to = previous / common::path_of(name);
        fs::create_directories(to.parent_path(), ec);
        if (ec ||
            !fs::copy_file(base / common::path_of(name), to, fs::copy_options::overwrite_existing, ec)) {
            return std::unexpected("kopia ustawień emulatora: " + ec.message());
        }
        return {};
    };
    for (const auto& [name, text] : wanted->files) {
        const auto it = here->files.find(name);
        const fs::path rel = common::path_of(name);
        if ((it != here->files.end() &&
             portable_settings(f->name, name, it->second) == portable_settings(f->name, name, text)) ||
            through_link(base, rel) || here->foreign.contains(name)) {
            continue;
        }
        if (it != here->files.end() || here->skipped.contains(name)) {
            if (auto r = keep(name); !r) {
                return r;
            }
        }
        if (auto r =
                put_file(base / rel, with_local(*f, name, text, it != here->files.end() ? it->second : ""));
            !r) {
            return r;
        }
    }
    for (const auto& [name, text] : here->files) {
        // Plik z wartościami komputera zostaje.
        if (wanted->files.empty() || wanted->files.contains(name) || wanted->skipped.contains(name) ||
            std::ranges::any_of(f->rules, [&](const Rule& r) {
                return (&r == &f->rules.front() || *r.local != '\0') && fits(r, low(name));
            })) {
            continue;
        }
        if (auto r = keep(name); !r) {
            return r;
        }
        fs::remove(base / common::path_of(name), ec);
        if (ec) {
            return std::unexpected("zapis ustawień emulatora: " + ec.message());
        }
    }
    const auto now = contents(*f, base);
    return now ? remember(*f, emu, now->files, account) : std::unexpected(now.error());
}

std::expected<void, std::string> save_emu_profile(const EmuProfile& emu, const fs::path& mine,
                                                  const std::string& account) {
    const Family* f = family_of(emu.family);
    if (f == nullptr) {
        return {};
    }
    const fs::path base = base_of(*f, emu);
    const auto now = contents(*f, base);
    const auto before = contents(*f, mine);
    if (!now || !before) {
        return std::unexpected(!now ? now.error() : before.error());
    }
    if (now->files.empty()) {
        return {};  // emulator nic nie zapisał: kopia gracza zostaje
    }
    std::error_code ec;
    for (const auto& [name, raw] : now->files) {
        const std::string text = portable_settings(f->name, name, raw);
        const auto it = before->files.find(name);
        if (it == before->files.end() || it->second != text) {
            const fs::path rel = common::path_of(name);
            if (auto r = put_file(mine / rel, text); !r) {
                return r;
            }
            // Czas zmiany w emulatorze: przy dwóch urządzeniach wygrywa nowsza zmiana, nie późniejsza kopia.
            [[maybe_unused]] const bool same_time = copy_mtime(base / rel, mine / rel);
        }
    }
    for (const auto& [name, text] : before->files) {
        // Plik pominięty (za duży, za dowiązaniem) nadal istnieje, więc kopia zostaje.
        if (!now->files.contains(name) && !fs::exists(base / common::path_of(name), ec) && !ec) {
            fs::remove(mine / common::path_of(name), ec);
        }
    }
    return remember(*f, emu, now->files, account);
}

}  // namespace es::cli::app
