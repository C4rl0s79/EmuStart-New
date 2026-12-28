#include "es/srv/emu/release_source.hpp"

#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <map>
#include <regex>
#include <set>

namespace json = boost::json;

namespace es::srv::emu {
namespace {

std::string str(const json::object& o, std::string_view key) {
    const auto* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->as_string()) : std::string{};
}

bool regex_search_icase(std::string_view text, std::string_view pattern) {
    try {
        const std::regex rx(pattern.begin(), pattern.end(), std::regex::ECMAScript | std::regex::icase);
        return std::regex_search(text.begin(), text.end(), rx);
    } catch (const std::regex_error&) {
        return false;  // wzorzec z katalogu niepoprawny: brak dopasowania
    }
}

}  // namespace

std::expected<std::vector<NeededItem>, std::string> needed_items(db::Database& db,
                                                                 const EmulatorCatalog& catalog) {
    auto sys = db.prepare("SELECT DISTINCT system_id FROM rom_variants ORDER BY system_id");
    // Domyślny z katalogu i wybrany w panelu (8-31).
    auto top = db.prepare(
        "SELECT choice_key FROM system_defaults d WHERE d.system_id = ?1 AND (d.priority = (SELECT "
        "MIN(priority) "
        "FROM system_defaults WHERE system_id = ?1) OR EXISTS (SELECT 1 FROM system_choice a "
        "WHERE a.system_id = d.system_id AND a.choice_key = d.choice_key) OR "
        "EXISTS (SELECT 1 FROM user_system_choice u WHERE u.system_id = d.system_id "
        "AND u.choice_key = d.choice_key) OR EXISTS (SELECT 1 FROM user_game_choice u "
        "JOIN games g ON g.id = u.game_id WHERE g.system_id = d.system_id AND g.deleted = 0 "
        "AND u.choice_key = d.choice_key) OR EXISTS (SELECT 1 FROM package_versions v "
        "WHERE v.package_id = d.choice_key || ':nightly' AND v.state = 'current') OR "
        "(d.choice_key LIKE 'core:%' AND NOT EXISTS (SELECT 1 FROM libretro_snapshot)))");
    if (!sys || !top) {
        return std::unexpected("needed_items: prepare");
    }
    std::map<std::string, std::set<std::string>> emus;   // emulator → systemy
    std::map<std::string, std::set<std::string>> cores;  // rdzeń → systemy
    for (;;) {
        auto row = sys->step();
        if (!row) {
            return std::unexpected("needed_items: " + row.error().message);
        }
        if (!*row) {
            break;
        }
        const std::string system = sys->column_text(0);
        if (!top->reset() || !top->bind_text(1, system)) {
            return std::unexpected("needed_items: bind");
        }
        for (;;) {
            const auto choice = top->step();
            if (!choice) {
                return std::unexpected("needed_items: " + choice.error().message);
            }
            if (!*choice) {
                break;
            }
            const std::string key = top->column_text(0);
            if (key.starts_with("emu:")) {
                emus[key.substr(4)].insert(system);
            } else if (key.starts_with("core:")) {
                cores[key.substr(5)].insert(system);
            }
        }
    }
    // Amiga: capsimg (obrazy .ipf) razem z rdzeniem PUAE (EmustartNXT `plan`).
    if (const auto puae = cores.find("puae"); puae != cores.end()) {
        cores["capsimg"] = puae->second;
    }
    std::vector<NeededItem> out;
    if (!cores.empty()) {
        std::set<std::string> all;
        for (const auto& [name, s] : cores) {
            all.insert(s.begin(), s.end());
        }
        emus["retroarch"].insert(all.begin(), all.end());
    }
    for (const EmulatorDef& e : catalog.emulators) {  // kolejność katalogu
        if (const auto it = emus.find(e.id); it != emus.end()) {
            out.push_back({e.id, {}, {it->second.begin(), it->second.end()}});
        }
    }
    for (const auto& [name, s] : cores) {
        out.push_back({{}, name, {s.begin(), s.end()}});
    }
    return out;
}

std::expected<bool, std::string> any_item_missing(db::Database& db, const std::vector<NeededItem>& items) {
    // Wydanie czekające na zgodę administratora też jest już pobrane.
    auto st = db.prepare(
        "SELECT EXISTS (SELECT 1 FROM package_versions WHERE package_id IN (?1 || ':nightly', ?1 || "
        "':stable')) OR EXISTS (SELECT 1 FROM emulator_releases WHERE emulator_id = ?2)");
    if (!st) {
        return std::unexpected("any_item_missing: prepare");
    }
    for (const NeededItem& i : items) {
        const std::string id = i.core.empty() ? "emu:" + i.emulator_id : "core:" + i.core;
        if (!st->reset() || !st->bind_text(1, id) || !st->bind_text(2, i.emulator_id)) {
            return std::unexpected("any_item_missing: bind");
        }
        const auto row = st->step();
        if (!row || !*row) {
            return std::unexpected("any_item_missing: baza");
        }
        if (st->column_int(0) == 0) {
            return true;
        }
    }
    return false;
}

std::expected<LatestRelease, std::string> parse_github_release(std::string_view text,
                                                               std::string_view asset_regex) {
    boost::system::error_code ec;
    const json::value v = json::parse(text, ec);
    if (ec || !v.is_object()) {
        return std::unexpected("GitHub: niezrozumiała odpowiedź");
    }
    const auto& o = v.as_object();
    const auto* draft = o.if_contains("draft");
    const auto* pre = o.if_contains("prerelease");
    if ((draft != nullptr && draft->is_bool() && draft->as_bool()) ||
        (pre != nullptr && pre->is_bool() && pre->as_bool())) {
        return std::unexpected("GitHub: najnowsze wydanie to szkic albo pre-release");
    }
    std::string tag = str(o, "tag_name");
    if (tag.empty()) {
        tag = str(o, "name");
    }
    static constexpr std::array<std::string_view, 4> kRolling{"latest", "continuous", "preview", "nightly"};
    if (std::ranges::find(kRolling, tag) != kRolling.end()) {
        tag += "@" + str(o, "published_at").substr(0, 10);
    }
    if (tag.empty() || tag.size() > 128) {
        return std::unexpected("GitHub: brak wersji wydania");
    }
    const auto* assets = o.if_contains("assets");
    if (assets == nullptr || !assets->is_array()) {
        return std::unexpected("GitHub: brak zasobów wydania " + tag);
    }
    for (const json::value& a : assets->as_array()) {
        if (!a.is_object()) {
            continue;
        }
        const auto& ao = a.as_object();
        const std::string name = str(ao, "name");
        const std::string url = str(ao, "browser_download_url");
        if (name.empty() || !url.starts_with("https://") || !regex_search_icase(name, asset_regex)) {
            continue;
        }
        LatestRelease r{tag, url, name, std::nullopt};
        if (const std::string d = str(ao, "digest"); d.starts_with("sha256:")) {
            r.digest = crypto::sha256_from_hex(std::string_view(d).substr(7));
        }
        return r;
    }
    return std::unexpected("GitHub: brak pliku pasującego do wzorca w wydaniu " + tag);
}

std::expected<LatestRelease, std::string> parse_dolphin_tags(std::string_view text) {
    boost::system::error_code ec;
    const json::value v = json::parse(text, ec);
    if (ec || !v.is_array()) {
        return std::unexpected("Dolphin: niezrozumiała lista tagów");
    }
    static const std::regex kRelease(R"(\d{4}[a-z]?)");
    std::string best;
    for (const json::value& t : v.as_array()) {
        const std::string name = t.is_object() ? str(t.as_object(), "name") : std::string{};
        if (std::regex_match(name, kRelease) && name > best) {
            best = name;
        }
    }
    if (best.empty()) {
        return std::unexpected("Dolphin: brak tagów wydań");
    }
    const std::string asset = "dolphin-" + best + "-x64.7z";
    return LatestRelease{best, "https://dl.dolphin-emu.org/releases/" + best + "/" + asset, asset,
                         std::nullopt};
}

std::expected<LatestRelease, std::string> parse_eden_page(std::string_view html,
                                                          std::string_view asset_regex) {
    static const std::regex kVersion(R"(https://stable\.eden-emu\.dev/(v[\d.]+(?:-rc\d+)?)/)");
    static const std::regex kUrl(R"(https://stable\.eden-emu\.dev/[^"'<>\s)]+)");
    const std::string page(html.substr(0, std::size_t{4} << 20U));
    std::smatch ver;
    if (!std::regex_search(page, ver, kVersion)) {
        return std::unexpected("Eden: nie umiem odczytać strony wydań");
    }
    const std::string version = ver[1].str();
    for (auto it = std::sregex_iterator(page.begin(), page.end(), kUrl); it != std::sregex_iterator(); ++it) {
        const std::string url = it->str();
        const std::string name = url.substr(url.rfind('/') + 1);
        if (url.find("/" + version + "/") != std::string::npos && regex_search_icase(name, asset_regex)) {
            return LatestRelease{version, url, name, std::nullopt};
        }
    }
    return std::unexpected("Eden: brak paczki pasującej do wzorca w " + version);
}

std::expected<std::string, std::string> buildbot_version(std::string_view last_modified) {
    // RFC 1123: "Wed, 21 Oct 2026 07:28:00 GMT"
    static const std::regex kDate(R"(\w{3}, (\d{2}) (\w{3}) (\d{4}) )");
    static constexpr std::array<std::string_view, 12> kMonths{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::string text(last_modified);
    std::smatch m;
    if (!std::regex_search(text, m, kDate)) {
        return std::unexpected("buildbot: brak daty pliku");
    }
    const auto month = std::ranges::find(kMonths, m[2].str());
    if (month == kMonths.end()) {
        return std::unexpected("buildbot: zła data pliku");
    }
    const auto mm = static_cast<int>(month - kMonths.begin()) + 1;
    return "nightly-" + m[3].str() + (mm < 10 ? "0" : "") + std::to_string(mm) + m[1].str();
}

std::string buildbot_url(std::string_view core) {
    // Sprawdzone 2026-12-22: RetroArch nightly w `x86_64/`, rdzenie w `x86_64/latest/`.
    constexpr std::string_view kBase = "https://buildbot.libretro.com/nightly/windows/x86_64/";
    return core.empty() ? std::string(kBase) + "RetroArch.7z"
                        : std::string(kBase) + "latest/" + std::string(core) + "_libretro.dll.zip";
}

}  // namespace es::srv::emu
