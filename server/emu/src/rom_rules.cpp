#include "es/srv/emu/rom_rules.hpp"

#include "es/api/dto.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <ranges>
#include <regex>
#include <set>
#include <unordered_map>

namespace es::srv::emu {

namespace {

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim_ws(std::string_view s, std::string_view chars = " \t\r\n") {
    const auto b = s.find_first_not_of(chars);
    if (b == std::string_view::npos) {
        return {};
    }
    const auto e = s.find_last_not_of(chars);
    return std::string(s.substr(b, e - b + 1));
}

std::string collapse_spaces(std::string_view s) {
    std::string out;
    bool prev_sp = true;
    for (const char ch : s) {
        if (std::isspace(static_cast<unsigned char>(ch)) != 0) {
            if (!prev_sp) {
                out.push_back(' ');
                prev_sp = true;
            }
        } else {
            out.push_back(ch);
            prev_sp = false;
        }
    }
    if (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

// Aliasy folderów No-Intro / Redump / WHDLoad / ES-DE (port z EmuStartNXT/systems.py).
const std::unordered_map<std::string, std::string>& folder_aliases() {
    static const std::unordered_map<std::string, std::string> kAliases = [] {
        constexpr std::array<std::pair<std::string_view, std::string_view>, 88> kRaw = {{
            {"WHDLoad Games", "amigawhdgames"},
            {"Amiga WHDLoad Games", "amigawhdgames"},
            {"Commodore - Amiga - WHDLoad Games", "amigawhdgames"},
            {"Commodore Amiga - WHDLoad - Games", "amigawhdgames"},
            {"amiga-whdload-games", "amigawhdgames"},
            {"whdload_games", "amigawhdgames"},
            {"WHDLoad Demos", "amigawhddemos"},
            {"Amiga WHDLoad Demos", "amigawhddemos"},
            {"Commodore - Amiga - WHDLoad Demos", "amigawhddemos"},
            {"Commodore Amiga - WHDLoad - Demos", "amigawhddemos"},
            {"amiga-whdload-demos", "amigawhddemos"},
            {"whdload_demos", "amigawhddemos"},
            {"3DO Interactive Multiplayer", "3do"},
            {"Panasonic - 3DO Interactive Multiplayer", "3do"},
            {"Microsoft - Xbox 360", "xbox360"},
            {"Nintendo - GameCube", "gamecube"},
            {"Nintendo - Wii", "wii"},
            {"Sega - Dreamcast", "dreamcast"},
            {"Sega - Mega CD & Sega CD", "segacd"},
            {"Sega - Saturn", "saturn"},
            {"Sony - PlayStation", "psx"},
            {"Sony - PlayStation 2", "ps2"},
            {"Sony - PlayStation 3", "ps3"},
            {"Sony - PlayStation Portable", "psp"},
            {"Sony - PlayStation Portable (PSN) (Decrypted)", "psp"},
            {"Sony - PlayStation Portable (PSN) (Minis) (Decrypted)", "psp"},
            {"Atari - Atari 2600", "atari2600"},
            {"Atari - Atari 5200", "atari5200"},
            {"Atari - Atari 7800 (BIN)", "atari7800"},
            {"Atari - Atari Jaguar (J64)", "atarijaguar"},
            {"Atari - Atari Lynx (LYX)", "lynx"},
            {"Atari - 8-bit Family", "atari800"},
            {"Atari - Atari ST", "atarist"},
            {"Bandai - WonderSwan", "wswan"},
            {"Bandai - WonderSwan Color", "wswanc"},
            {"Coleco - ColecoVision", "colecovision"},
            {"Commodore - Amiga", "amiga"},
            {"Commodore - Commodore 64", "c64"},
            {"Commodore - VIC-20", "vic20"},
            {"Commodore - Plus-4", "plus4"},
            {"Emerson - Arcadia 2001", "arcadia"},
            {"Epoch - Super Cassette Vision", "scv"},
            {"Epoch - Game Pocket Computer", "gamepock"},
            {"Fairchild - Channel F", "channelf"},
            {"FinalBurn Neo - Arcade Games", "fbneo"},
            {"GCE - Vectrex", "vectrex"},
            {"Magnavox - Odyssey 2", "odyssey2"},
            {"Mattel - Intellivision", "intellivision"},
            {"Microsoft - MSX", "msx"},
            {"Microsoft - MSX2", "msx2"},
            {"NEC - PC Engine - TurboGrafx-16", "pcengine"},
            {"NEC - PC Engine SuperGrafx", "supergrafx"},
            {"NEC - PC-98", "pc98"},
            {"Nintendo - Family Computer Disk System (FDS)", "fds"},
            {"Nintendo - Game & Watch", "gameandwatch"},
            {"Nintendo - Game Boy", "gb"},
            {"Nintendo - Game Boy Advance", "gba"},
            {"Nintendo - Game Boy Color", "gbc"},
            {"Nintendo - Nintendo 64 (BigEndian)", "n64"},
            {"Nintendo - Nintendo 64DD", "n64dd"},
            {"Nintendo - Nintendo DS (Decrypted)", "nds"},
            {"Nintendo - Nintendo Entertainment System (Headered)", "nes"},
            {"Nintendo - Pokemon Mini", "pokemini"},
            {"Nintendo - Satellaview", "satellaview"},
            {"Nintendo - Sufami Turbo", "sufami"},
            {"Nintendo - Super Nintendo Entertainment System", "snes"},
            {"Nintendo - Virtual Boy", "virtualboy"},
            {"SNK - NeoGeo Pocket", "ngp"},
            {"SNK - NeoGeo Pocket Color", "ngpc"},
            {"Sega - 32X", "sega32x"},
            {"Sega - Game Gear", "gamegear"},
            {"Sega - Master System - Mark III", "mastersystem"},
            {"Sega - Mega Drive - Genesis", "megadrive"},
            {"Sega - PICO", "pico"},
            {"Sinclair - ZX Spectrum +3", "zxspectrum"},
            {"Tiger - Game.com", "gamecom"},
            {"Watara - Supervision", "supervision"},
            {"Welback - Mega Duck", "megaduck"},
            {"Nintendo - Famicom", "nes"},
            {"Nintendo - Super Famicom", "snes"},
            {"Sega - Mega Drive", "megadrive"},
            {"Sega - Genesis", "megadrive"},
            {"Sega - Master System", "mastersystem"},
            {"NEC - PC Engine", "pcengine"},
            {"NEC - TurboGrafx-16", "pcengine"},
            {"atarilynx", "lynx"},
            {"gc", "gamecube"},
            {"ps1", "psx"},
        }};
        std::unordered_map<std::string, std::string> m;
        for (const auto& [k, v] : kRaw) {
            m.emplace(fold_folder_name(k), std::string(v));
        }
        return m;
    }();
    return kAliases;
}

std::string map_lang_code(std::string_view tok) {
    static const std::unordered_map<std::string, std::string> kLang = {
        {"en", "en"}, {"eng", "en"}, {"english", "en"}, {"fr", "fr"}, {"fre", "fr"}, {"french", "fr"},
        {"de", "de"}, {"ger", "de"}, {"german", "de"},  {"es", "es"}, {"spa", "es"}, {"spanish", "es"},
        {"it", "it"}, {"ita", "it"}, {"italian", "it"}, {"pt", "pt"}, {"por", "pt"}, {"br", "pt"},
        {"pl", "pl"}, {"pol", "pl"}, {"polish", "pl"},  {"ru", "ru"}, {"rus", "ru"}, {"russian", "ru"},
        {"nl", "nl"}, {"dut", "nl"}, {"sv", "sv"},      {"ja", "ja"}, {"jp", "ja"},  {"jpn", "ja"},
        {"ko", "ko"}, {"zh", "zh"},  {"cs", "cs"},      {"hu", "hu"}, {"tr", "tr"},
    };
    const std::string t = lower_ascii(trim_ws(tok));
    for (const std::size_t len : {t.size(), std::size_t{3}, std::size_t{2}}) {
        if (t.size() >= len) {
            if (const auto it = kLang.find(t.substr(0, len)); it != kLang.end()) {
                return it->second;
            }
        }
    }
    return {};
}

std::string stem_of(std::string_view rel) {
    std::string s(rel);
    std::ranges::replace(s, '\\', '/');
    const auto slash = s.rfind('/');
    const std::string_view base =
        slash == std::string::npos ? std::string_view(s) : std::string_view(s).substr(slash + 1);
    const auto dot = base.rfind('.');
    return std::string(dot == std::string_view::npos ? base : base.substr(0, dot));
}

std::string dir_of(std::string_view rel) {
    std::string s(rel);
    std::ranges::replace(s, '\\', '/');
    const auto slash = s.rfind('/');
    return slash == std::string::npos ? std::string{} : lower_ascii(s.substr(0, slash));
}

std::string ext_lower(std::string_view rel) {
    const auto dot = rel.rfind('.');
    return dot == std::string_view::npos ? std::string{} : lower_ascii(rel.substr(dot));
}

}  // namespace

std::string fold_folder_name(std::string_view name) {
    static const std::regex kBrackets(R"(\s*\[[^\]]*\])");
    static const std::regex kNkit(R"(\s+-\s+NKit.*$)", std::regex::icase);
    static const std::regex kRetool(R"(\s*\((Retool|1G1R)\))", std::regex::icase);
    std::string s(name);
    s = std::regex_replace(s, kBrackets, "");
    s = std::regex_replace(s, kNkit, "");
    s = std::regex_replace(s, kRetool, "");
    std::string out;
    out.reserve(s.size());
    for (const unsigned char ch : s) {
        if (std::isalnum(ch) != 0 || ch == '+' || ch == '&') {
            out.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return out;
}

std::optional<std::string> match_folder(const SystemsCatalog& systems, std::string_view folder_name) {
    if (const SystemDef* direct = systems.find(folder_name); direct != nullptr) {
        return direct->id;
    }
    const std::string folded = fold_folder_name(folder_name);
    if (folded.empty()) {
        return std::nullopt;
    }
    const auto& aliases = folder_aliases();
    if (const auto it = aliases.find(folded); it != aliases.end()) {
        if (const SystemDef* s = systems.find(it->second); s != nullptr) {
            return s->id;
        }
    }
    for (const SystemDef& s : systems.systems) {
        if (fold_folder_name(s.libretro_db) == folded || fold_folder_name(s.name) == folded ||
            fold_folder_name(s.launchbox_platform) == folded) {
            return s.id;
        }
    }
    return std::nullopt;
}

std::pair<std::string, std::string> whd_title(std::string_view stem, bool /*demo*/) {
    static const std::unordered_map<std::string, std::string> kTags = {
        {"aga", "AGA"},       {"ecs", "ECS"},     {"ocs", "OCS"},         {"cd32", "CD32"},
        {"cdtv", "CDTV"},     {"ntsc", "NTSC"},   {"pal", "PAL"},         {"fast", "Fast"},
        {"slow", "Slow"},     {"chip", "Chip"},   {"files", "Files"},     {"image", "Image"},
        {"lowmem", "LowMem"}, {"demo", "Demo"},   {"preview", "Preview"}, {"beta", "Beta"},
        {"alt", "Alt"},       {"music", "Music"}, {"2disk", "2 Disk"},    {"1disk", "1 Disk"},
    };
    static const std::set<std::string> kLangs = {"de", "fr", "it", "es", "pl", "se", "dk", "fi",
                                                 "nl", "cz", "gr", "hu", "no", "pt", "en"};
    static const std::regex kVer(R"(^v\d[\d.]*[a-z]?$)", std::regex::icase);
    static const std::regex kNum(R"(^\d{3,5}$)");

    const auto split_camel = [](std::string_view s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '&') {
                out += " & ";
                continue;
            }
            if (i > 0) {
                const unsigned char prev = static_cast<unsigned char>(s[i - 1]);
                const bool lower_to_upper = std::islower(prev) != 0 && std::isupper(c) != 0;
                const bool alpha_to_digit = std::isalpha(prev) != 0 && std::isdigit(c) != 0;
                const bool digit_to_upper = std::isdigit(prev) != 0 && std::isupper(c) != 0;
                const bool acronym_end = i + 1 < s.size() && std::isupper(prev) != 0 &&
                                         std::isupper(c) != 0 &&
                                         std::islower(static_cast<unsigned char>(s[i + 1])) != 0;
                if (lower_to_upper || alpha_to_digit || digit_to_upper || acronym_end) {
                    out.push_back(' ');
                }
            }
            out.push_back(static_cast<char>(c));
        }
        return collapse_spaces(out);
    };

    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos <= stem.size()) {
        const auto u = stem.find('_', pos);
        parts.emplace_back(u == std::string_view::npos ? stem.substr(pos) : stem.substr(pos, u - pos));
        if (u == std::string_view::npos) {
            break;
        }
        pos = u + 1;
    }
    const std::string title = parts.empty() ? std::string{} : split_camel(parts[0]);
    std::string tags;
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const std::string low = lower_ascii(parts[i]);
        std::string label;
        if (std::regex_match(low, kVer)) {
            label = parts[i];
        } else if (std::regex_match(parts[i], kNum)) {
            continue;
        } else if (const auto it = kTags.find(low); it != kTags.end()) {
            label = it->second;
        } else if (kLangs.contains(low)) {
            label = low;
            label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        } else {
            label = split_camel(parts[i]);
        }
        if (!label.empty()) {
            if (!tags.empty()) {
                tags.push_back(' ');
            }
            tags += "(" + label + ")";
        }
    }
    return {title, tags};
}

std::optional<DiscMatch> disc_of(std::string_view stem) {
    static const std::regex kDiscToken(R"(\s*\((?:disc|disk|cd)\s*(\d+|[a-z])(?![a-z])[^)]*\))",
                                       std::regex::icase);
    std::string s(stem);
    std::smatch m;
    if (!std::regex_search(s, m, kDiscToken)) {
        return std::nullopt;
    }
    const std::string prefix = trim_ws(s.substr(0, static_cast<std::size_t>(m.position())));
    if (prefix.empty()) {
        return std::nullopt;
    }
    const std::string tok = m[1].str();
    int idx = 0;
    if (std::isdigit(static_cast<unsigned char>(tok[0])) != 0) {
        for (const char ch : tok) {
            idx = idx * 10 + (ch - '0');
        }
    } else {
        idx = std::toupper(static_cast<unsigned char>(tok[0])) - 'A' + 1;
    }
    const std::string tail = trim_ws(s.substr(static_cast<std::size_t>(m.position() + m.length())), " \t-_");
    return DiscMatch{prefix, idx, tail};
}

bool mergeable_disc(std::string_view system_id, std::string_view stem) {
    if (lower_ascii(system_id) == "amigawhddemos") {
        return false;
    }
    static const std::regex kNoMerge(R"(\b(?:cd32|cdtv)\b|disk\s*writer)", std::regex::icase);
    const std::string combined = std::string(system_id) + " " + std::string(stem);
    return !std::regex_search(combined, kNoMerge);
}

std::vector<std::string> playlist_entries(const std::vector<std::string>& rels) {
    static const std::set<std::string> kTrackExts = {".bin", ".raw",  ".wav", ".sub",
                                                     ".ape", ".flac", ".ogg", ".mp3"};
    std::set<std::string> ccd_stems;
    for (const std::string& r : rels) {
        if (ext_lower(r) == ".ccd") {
            const auto dot = r.rfind('.');
            ccd_stems.insert(lower_ascii(r.substr(0, dot)));
        }
    }
    std::vector<std::string> out;
    for (const std::string& r : rels) {
        const std::string ext = ext_lower(r);
        if (kTrackExts.contains(ext)) {
            continue;
        }
        if (ext == ".img") {
            const auto dot = r.rfind('.');
            if (ccd_stems.contains(lower_ascii(r.substr(0, dot)))) {
                continue;
            }
        }
        out.push_back(r);
    }
    return out.empty() ? rels : out;
}

std::vector<MergedRom> merge_discs(const std::vector<ScanUnit>& units, std::string_view system_id) {
    struct Member {
        DiscMatch dm;
        const ScanUnit* unit = nullptr;
    };
    std::vector<MergedRom> out;
    std::map<std::pair<std::string, std::string>, std::vector<Member>> groups;
    for (const ScanUnit& u : units) {
        const std::string stem = stem_of(u.entry_rel);
        const auto d = mergeable_disc(system_id, stem) ? disc_of(stem) : std::nullopt;
        if (!d) {
            out.push_back({u.entry_rel, u.files, false, ""});
            continue;
        }
        groups[{dir_of(u.entry_rel), lower_ascii(d->prefix)}].push_back({*d, &u});
    }
    for (auto& [key, members] : groups) {
        std::set<int> idxs;
        for (const Member& m : members) {
            idxs.insert(m.dm.index);
        }
        std::vector<std::vector<Member>> parts;
        if (idxs.size() < members.size()) {
            std::map<std::string, std::vector<Member>> sub;
            for (const Member& m : members) {
                sub[lower_ascii(m.dm.tail)].push_back(m);
            }
            for (auto& [tk, vec] : sub) {
                parts.push_back(std::move(vec));
            }
        } else {
            parts.push_back(std::move(members));
        }
        for (auto& part : parts) {
            std::ranges::sort(part, [](const Member& a, const Member& b) {
                if (a.dm.index != b.dm.index) {
                    return a.dm.index < b.dm.index;
                }
                return lower_ascii(a.unit->entry_rel) < lower_ascii(b.unit->entry_rel);
            });
            std::vector<std::string> files;
            std::set<std::string> tails;
            for (const Member& m : part) {
                files.insert(files.end(), m.unit->files.begin(), m.unit->files.end());
                tails.insert(m.dm.tail);
            }
            std::string name = part[0].dm.prefix;
            if (tails.size() == 1 && !part[0].dm.tail.empty()) {
                name += " " + part[0].dm.tail;
            }
            out.push_back({part[0].unit->entry_rel, std::move(files), part.size() > 1,
                           part.size() > 1 ? std::move(name) : std::string{}});
        }
    }
    return out;
}

std::string base_title(std::string_view name) {
    static const std::regex kBrackets(R"([\[(][^\])]*[\])])");
    const std::string stripped = std::regex_replace(std::string(name), kBrackets, " ");
    return lower_ascii(collapse_spaces(stripped));
}

std::string translation_lang(std::string_view name) {
    static const std::regex kTag(R"([\[(]\s*T[-+]\s*([A-Za-z]+))", std::regex::icase);
    static const std::regex kFolderT(R"((?:^|[\s\[(_])T\s*[-+]\s*([A-Za-z]{2,}))", std::regex::icase);
    const std::string s(name);
    std::smatch m;
    if (std::regex_search(s, m, kTag)) {
        if (auto c = map_lang_code(m[1].str()); !c.empty()) {
            return c;
        }
    }
    if (std::regex_search(s, m, kFolderT)) {
        if (auto c = map_lang_code(m[1].str()); !c.empty()) {
            return c;
        }
    }
    return {};
}

bool is_translation(std::string_view name) {
    static const std::regex kTag(R"([\[(]\s*T[-+]\s*([A-Za-z]+))", std::regex::icase);
    const std::string s(name);
    return std::regex_search(s, kTag);
}

bool is_translation_pool(std::string_view folder_name) {
    static const std::regex kPool(R"((?:^|[\s\[(_])T\s*[-+]\s*[A-Za-z]{2,}|translat|tlumacz|traduc|ubersetz)",
                                  std::regex::icase);
    const std::string s(folder_name);
    return std::regex_search(s, kPool);
}

std::string strip_pool_tag(std::string_view folder_name) {
    static const std::regex kBrackets(R"([\[(][^\])]*[\])])");
    static const std::regex kFolderT(R"((?:^|[\s\[(_])T\s*[-+]\s*([A-Za-z]{2,}))", std::regex::icase);
    static const std::regex kWords(R"(\b(collection|translations?|translated|kolekcja)\b)",
                                   std::regex::icase);
    std::string out(folder_name);
    out = std::regex_replace(out, kBrackets, " ");
    out = std::regex_replace(out, kFolderT, " ");
    out = std::regex_replace(out, kWords, " ");
    return trim_ws(collapse_spaces(out), " -_");
}

std::pair<std::string, std::string> split_title(std::string_view name) {
    static const std::regex kTagSplit(R"(\s+(?=[(\[]))");
    const std::string s(name);
    std::smatch m;
    if (!std::regex_search(s, m, kTagSplit)) {
        return {trim_ws(s), {}};
    }
    const auto pos = static_cast<std::size_t>(m.position());
    return {trim_ws(s.substr(0, pos)), trim_ws(s.substr(pos + static_cast<std::size_t>(m.length())))};
}

std::pair<std::optional<std::string>, std::string> split_system(const SystemsCatalog& systems,
                                                                std::string_view folder_name) {
    const std::string base = strip_pool_tag(folder_name);
    if (base.empty()) {
        return {std::nullopt, {}};
    }
    if (auto es = match_folder(systems, base)) {
        return {std::move(es), {}};
    }
    std::vector<std::string> parts;
    for (std::size_t from = 0;;) {
        const auto at = base.find(" - ", from);
        parts.push_back(base.substr(from, at == std::string::npos ? std::string::npos : at - from));
        if (at == std::string::npos) {
            break;
        }
        from = at + 3;
    }
    for (std::size_t k = parts.size() - 1; k > 0; --k) {
        std::string prefix = parts[0];
        for (std::size_t i = 1; i < k; ++i) {
            prefix += " - " + parts[i];
        }
        if (auto es = match_folder(systems, prefix)) {
            std::string rest;
            if (folder_name.starts_with(prefix)) {
                rest = std::string(folder_name.substr(prefix.size()));
            } else {
                for (std::size_t i = k; i < parts.size(); ++i) {
                    rest += (i == k ? "" : " - ") + parts[i];
                }
            }
            return {std::move(es), trim_ws(rest, " -_")};
        }
    }
    return {std::nullopt, {}};
}

std::string pool_trans(const SystemsCatalog& systems, std::string_view folder_name,
                       std::string_view parent_name) {
    if (auto lang = translation_lang(folder_name); !lang.empty()) {
        return lang;
    }
    const auto [es, rest] = split_system(systems, folder_name);
    if (!rest.empty() && !is_translation_pool(folder_name)) {
        return "+" + rest;
    }
    auto lang = translation_lang(parent_name);
    return lang.empty() ? std::string("?") : lang;
}

NameLocales name_locales(std::string_view name) {
    static const std::set<std::string, std::less<>> kRegions = {
        "USA",       "Europe",    "Japan",   "World",       "Germany", "France",      "Spain",
        "Italy",     "UK",        "Korea",   "Brazil",      "Canada",  "Asia",        "China",
        "Australia", "Taiwan",    "Sweden",  "Netherlands", "Poland",  "Russia",      "Hong Kong",
        "Denmark",   "Norway",    "Finland", "Portugal",    "Greece",  "Scandinavia", "Latin America",
        "Mexico",    "Argentina", "India",   "New Zealand", "Belgium", "Austria",     "Switzerland",
        "Ireland",   "Turkey",    "Israel",  "Croatia",     "Czech",   "Hungary",     "South Africa"};
    static const std::set<std::string, std::less<>> kLangs = {
        "En", "Fr", "De", "Es", "It", "Pt", "Nl", "Sv", "No", "Da", "Fi", "Pl", "Ru", "Ja", "Ko", "Zh",
        "Cs", "Hu", "Tr", "El", "He", "Ar", "Ca", "Hr", "Ro", "Sk", "Sl", "Uk", "Bg", "Th", "Eu", "Gd"};
    NameLocales out;
    const auto add = [](std::vector<std::string>& list, std::string v) {
        if (list.size() < 16 && !std::ranges::contains(list, v)) {
            list.push_back(std::move(v));
        }
    };
    for (std::size_t open = name.find('('); open != std::string_view::npos; open = name.find('(', open + 1)) {
        const std::size_t close = name.find(')', open);
        if (close == std::string_view::npos) {
            break;
        }
        std::vector<std::string> parts;
        for (const auto part : std::views::split(name.substr(open + 1, close - open - 1), ',')) {
            parts.push_back(trim_ws(std::string_view(part)));
        }
        // Język z odmianą: `Pt-BR`, `Zh-Hans` — sprawdzany po pierwszych dwóch literach.
        const auto lang = [&](const std::string& p) {
            return kLangs.contains(p.substr(0, 2)) && (p.size() == 2 || (p.size() > 3 && p[2] == '-')) &&
                   api::is_language_tag(lower_ascii(p.substr(0, 2)) + p.substr(2));
        };
        if (std::ranges::all_of(parts, [](const std::string& p) { return kRegions.contains(p); })) {
            for (std::string& p : parts) {
                add(out.regions, std::move(p));
            }
        } else if (std::ranges::all_of(parts, lang)) {
            for (const std::string& p : parts) {
                add(out.languages, lower_ascii(p.substr(0, 2)) + p.substr(2));
            }
        }
    }
    return out;
}

std::optional<X360File> x360_file(std::string_view path) {
    static const std::regex kPath("[0-9a-f]{8}/([0-9a-f]{8})/[^/]+", std::regex::icase);
    std::match_results<std::string_view::const_iterator> m;
    if (!std::regex_match(path.begin(), path.end(), m, kPath)) {
        return std::nullopt;
    }
    const std::string kind = lower_ascii(m[1].str());
    static constexpr std::array<std::pair<std::string_view, X360File>, 6> kKinds{{
        {"000d0000", X360File::arcade},
        {"00007000", X360File::disc},
        {"00004000", X360File::installed},
        {"00080000", X360File::demo},
        {"00000002", X360File::addon},
        {"000b0000", X360File::addon},  // aktualizacja
    }};
    const auto* const hit = std::ranges::find(kKinds, kind, &std::pair<std::string_view, X360File>::first);
    return hit != kKinds.end() ? hit->second : X360File::other;
}

std::string rom_game_ext_id(std::string_view system_id, std::string_view base) {
    return std::string(system_id) + ":" + crypto::to_hex(crypto::sha256(base)).substr(0, 16);
}

bool is_bios_name(std::string_view name) {
    static const std::regex kBios(R"([\[(]\s*bios\b)", std::regex::icase);
    return std::regex_search(name.begin(), name.end(), kBios);
}

bool is_reissue(std::string_view name) {
    static const std::regex kReissue(
        R"(\((?:[^)]*\b(?:best|hits!?|budget|essentials|classics|platinum|price|fukyuuban|reprint|virtual console)\b[^)]*|hit squad[^)]*|value 1500|super value 2800|xplosiv|valusoft|sold out (?:software|extreme)|major wave|spike library)\))",
        std::regex::icase);
    return std::regex_search(name.begin(), name.end(), kReissue);
}

std::uint32_t detect_variant_tags(std::string_view name) {
    static const std::regex kBrackets(R"([\(\[]([^\)\]]+)[\)\]])");
    static const std::regex kBeta(
        R"(^(beta|alpha|possible proto|pre-?production|pre-?release|debug|location test|test version|work in progress|wip)\b)",
        std::regex::icase);
    static const std::regex kProto(R"(^proto(type)?\b)", std::regex::icase);
    static const std::regex kDemo(
        R"(^(demo|auto demo|tech demo|rolling demo|playable demo|kiosk|promo|sample|trial|preview|taikenban|not for resale)\b)",
        std::regex::icase);
    static const std::regex kPirate(R"(^pirate\b|\bbootleg\b)", std::regex::icase);
    static const std::regex kHack(R"(\bhack\b)", std::regex::icase);
    static const std::regex kUnl(R"(^(unl|unlicensed|aftermarket|homebrew)\b)", std::regex::icase);
    static const std::regex kProg(R"(^(program|test program|bios|utility|enhancement chip)\b)",
                                  std::regex::icase);
    static const std::regex kRev(R"(^rev\b|^v\d)", std::regex::icase);

    std::uint32_t mask = 0;
    if (is_translation(name)) {
        mask |= api::mask_bit(api::RomVariantTag::translation);
    }
    // Płyty z demami i programy testowe mają to w tytule, nie w nawiasie (reguły Retool).
    static const std::regex kDemoTitle(
        R"(\bdemo[- ]?(cd|dis[ck])\b|\bkiosk\b|\btaikenban\b|\btrial edition\b|@barai)", std::regex::icase);
    static const std::regex kProgTitle(R"(\b(sample|check) program\b)", std::regex::icase);
    if (std::regex_search(name.begin(), name.end(), kDemoTitle)) {
        mask |= api::mask_bit(api::RomVariantTag::demo);
    }
    if (std::regex_search(name.begin(), name.end(), kProgTitle)) {
        mask |= api::mask_bit(api::RomVariantTag::program);
    }
    const std::string s(name);
    for (std::sregex_iterator it(s.begin(), s.end(), kBrackets), end; it != end; ++it) {
        const std::string inner = (*it)[1].str();
        std::size_t pos = 0;
        while (pos <= inner.size()) {
            const auto comma = inner.find(',', pos);
            const std::string part =
                trim_ws(comma == std::string::npos ? std::string_view(inner).substr(pos)
                                                   : std::string_view(inner).substr(pos, comma - pos));
            if (!part.empty()) {
                if (std::regex_search(part, kProto)) {
                    mask |= api::mask_bit(api::RomVariantTag::prototype);
                } else if (std::regex_search(part, kBeta)) {
                    mask |= api::mask_bit(api::RomVariantTag::beta);
                }
                if (std::regex_search(part, kDemo)) {
                    mask |= api::mask_bit(api::RomVariantTag::demo);
                }
                if (std::regex_search(part, kPirate)) {
                    mask |= api::mask_bit(api::RomVariantTag::pirate);
                }
                if (std::regex_search(part, kHack)) {
                    mask |= api::mask_bit(api::RomVariantTag::hack);
                }
                if (std::regex_search(part, kUnl)) {
                    mask |= api::mask_bit(api::RomVariantTag::unlicensed);
                }
                if (std::regex_search(part, kProg)) {
                    mask |= api::mask_bit(api::RomVariantTag::program);
                }
                if (std::regex_search(part, kRev)) {
                    mask |= api::mask_bit(api::RomVariantTag::revision);
                }
                if (part == "b" || part.starts_with("b1") || part.starts_with("b2")) {
                    mask |= api::mask_bit(api::RomVariantTag::bad_dump);
                }
            }
            if (comma == std::string::npos) {
                break;
            }
            pos = comma + 1;
        }
    }
    return mask;
}

}  // namespace es::srv::emu
