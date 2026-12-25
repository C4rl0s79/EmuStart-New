#include "es/cli/app/gog_saves.hpp"

#include "save_files.hpp"

#include "es/api/dto.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;
using Result = std::expected<void, std::string>;
using Parts = std::vector<std::string>;

constexpr const char* kOwnSet = "wlasny";
constexpr std::size_t kCopiesKept = 5;

std::string folded(std::string s) {
    std::ranges::transform(s, s.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return s;
}

// Jak porównuje nazwy Windows: także polskie i inne litery spoza ASCII.
std::string same_name(const fs::path& p) {
    std::wstring w = p.wstring();
    CharLowerBuffW(w.data(), static_cast<DWORD>(w.size()));
    return common::utf8_of(fs::path(w));
}

std::string slashed(const fs::path& p) {
    std::string s = common::utf8_of(p.lexically_normal());
    std::ranges::replace(s, '\\', '/');
    while (s.ends_with('/')) {
        s.pop_back();
    }
    return s;
}

Parts split(std::string_view s) {
    Parts out;
    while (!s.empty()) {
        const auto slash = s.find('/');
        if (slash != 0) {
            out.emplace_back(s.substr(0, slash));
        }
        s = slash == std::string_view::npos ? std::string_view{} : s.substr(slash + 1);
    }
    return out;
}

// Foldery, których nigdy nie bierzemy w całości.
std::set<std::string> whole_folders(const ScriptFolders& f) {
    std::set<std::string> out;
    for (const fs::path& p :
         {f.app, f.app.parent_path(), f.documents, f.documents / "My Games", f.public_documents,
          f.public_documents.parent_path(), f.app_data, f.local_app_data, f.profile / "AppData",
          f.profile / "AppData" / "LocalLow", f.program_data, f.saved_games, f.profile, f.profile / "Desktop",
          f.profile / "Downloads", f.profile.parent_path()}) {
        if (!p.empty()) {
            out.insert(folded(slashed(p)));
        }
    }
    return out;
}

std::optional<std::string> expand(std::string_view rule, const ScriptFolders& f, const std::string& product) {
    std::string out;
    while (!rule.empty()) {
        const auto open = rule.find('<');
        out += rule.substr(0, open);
        if (open == std::string_view::npos) {
            break;
        }
        const auto close = rule.find('>', open);
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view name = rule.substr(open + 1, close - open - 1);
        const std::array<std::pair<std::string_view, std::string>, 13> places{{
            {"base", slashed(f.app)},
            {"root", slashed(f.app.parent_path())},
            {"game", common::utf8_of(f.app.filename())},
            {"home", slashed(f.profile)},
            {"storeGameId", product},
            {"storeUserId", "*"},
            {"osUserName", f.user_name},
            {"winAppData", slashed(f.app_data)},
            {"winLocalAppData", slashed(f.local_app_data)},
            {"winLocalAppDataLow", f.profile.empty() ? "" : slashed(f.profile / "AppData" / "LocalLow")},
            {"winDocuments", slashed(f.documents)},
            {"winPublic", slashed(f.public_documents.parent_path())},
            {"winProgramData", slashed(f.program_data)},
        }};
        const auto at = std::ranges::find(places, name, &std::pair<std::string_view, std::string>::first);
        if (at == places.end() || at->second.empty()) {
            return std::nullopt;
        }
        out += at->second;
        rule.remove_prefix(close + 1);
    }
    return out;
}

bool wild(std::string_view part) {
    return part.find_first_of("*?") != std::string_view::npos;
}

std::string set_id(std::string_view rule) {
    return "s" + crypto::to_hex(crypto::sha256(folded(std::string(rule)))).substr(0, 16);
}

std::optional<GogSaveSet> set_of(std::string_view rule, const ScriptFolders& folders,
                                 const std::string& product, const std::set<std::string>& whole) {
    const auto path = expand(rule, folders, product);
    if (!path || !fs::path(common::path_of(*path)).is_absolute()) {
        return std::nullopt;
    }
    Parts parts = split(*path);
    if (parts.size() < 2 || std::ranges::contains(parts, "..") || std::ranges::contains(parts, ".")) {
        return std::nullopt;
    }
    // Stała część poza ostatnim członem; plik i folder wyglądają wtedy w paczce tak samo.
    std::size_t fixed = 0;
    std::string folder;
    while (fixed + 1 < parts.size() && !wild(parts[fixed])) {
        folder += (folder.empty() ? "" : "/") + parts[fixed++];
    }
    if (fixed == 0) {
        return std::nullopt;
    }
    if (fixed == 1) {
        folder += '/';  // sam dysk
    }
    GogSaveSet out{set_id(rule), common::path_of(folder),
                   Parts(parts.begin() + static_cast<std::ptrdiff_t>(fixed), parts.end())};
    const std::string& first = out.pattern.front();
    const bool all = first.find_first_not_of("*?.") == std::string::npos;
    if ((all && (fixed == 1 || whole.contains(folded(folder)))) ||
        whole.contains(folded(folder + "/" + first))) {
        return std::nullopt;
    }
    return out;
}

// Czy wzorzec obejmuje ścieżkę: `full` = plik albo cały folder, inaczej folder, w którym może coś być.
bool covers(const Parts& pattern, std::size_t p, const Parts& path, std::size_t n, bool full) {
    if (p == pattern.size()) {
        return full;  // reszta ścieżki leży w pasującym folderze
    }
    if (n == path.size()) {
        return !full || std::ranges::all_of(pattern.begin() + static_cast<std::ptrdiff_t>(p), pattern.end(),
                                            [](const std::string& s) { return s == "**"; });
    }
    if (pattern[p] == "**") {
        return covers(pattern, p + 1, path, n, full) || covers(pattern, p, path, n + 1, full);
    }
    return detail::matches(path[n], pattern[p]) && covers(pattern, p + 1, path, n + 1, full);
}

// Plik, który Windows albo gra mogłyby uruchomić, nie jest zapisem.
bool runnable(std::string_view name) {
    static constexpr std::array<std::string_view, 32> kExt{
        ".exe", ".dll",  ".com", ".bat", ".cmd", ".scr", ".pif", ".cpl", ".msi", ".msp",        ".msc",
        ".ps1", ".psm1", ".vbs", ".vbe", ".js",  ".jse", ".wsf", ".wsh", ".hta", ".lnk",        ".url",
        ".scf", ".chm",  ".reg", ".jar", ".py",  ".pyw", ".sys", ".ocx", ".asi", ".application"};
    std::string low = folded(std::string(name));
    while (low.ends_with('.') || low.ends_with(' ')) {
        low.pop_back();  // Windows i tak je obcina
    }
    return low.contains(':') ||
           std::ranges::any_of(kExt, [&](std::string_view e) { return low.ends_with(e); });
}

using Live = std::map<std::string, fs::path>;  // nazwa w paczce → plik gry

Result walk(const GogSaveSet& set, const fs::path& dir, Parts& rel, std::uint64_t& bytes, Live& out) {
    std::error_code ec;
    if (!fs::exists(dir, ec) && !ec) {
        return {};
    }
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = common::utf8_of(it->path().filename());
        if (detail::linked(it->path()) || name.ends_with(".tmp") || runnable(name)) {
            continue;
        }
        rel.push_back(name);
        const bool whole = covers(set.pattern, 0, rel, 0, true);
        if (it->is_directory(ec)) {
            if (whole || covers(set.pattern, 0, rel, 0, false)) {
                if (auto r = walk(set, it->path(), rel, bytes, out); !r) {
                    return r;
                }
            }
        } else if (whole) {
            std::string key = set.id;
            for (const std::string& part : rel) {
                key.append("/").append(part);
            }
            WIN32_FILE_ATTRIBUTE_DATA a{};
            if (GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &a) == 0) {
                return std::unexpected("odczyt zapisu gry: " + name);
            }
            bytes += (static_cast<std::uint64_t>(a.nFileSizeHigh) << 32U) | a.nFileSizeLow;
            out.emplace(std::move(key), it->path());
            if (out.size() > api::kMaxSaveFiles || std::cmp_greater(bytes, api::kMaxSaveBundle)) {
                return std::unexpected(std::string("zapisy tej gry są za duże, żeby je wymieniać"));
            }
        }
        rel.pop_back();
    }
    return ec ? Result(std::unexpected("odczyt zapisów gry: " + ec.message())) : Result{};
}

std::expected<Live, std::string> live_files(const GogSaves& g) {
    Live out;
    std::uint64_t bytes = 0;
    for (const GogSaveSet& set : g.sets) {
        std::error_code ec;
        if (!fs::exists(set.folder.root_path(), ec)) {
            return std::unexpected("dysk z zapisami gry jest odłączony: " +
                                   common::utf8_of(set.folder.root_path()));
        }
        Parts rel;
        if (auto r = walk(set, set.folder, rel, bytes, out); !r) {
            return std::unexpected(r.error());
        }
    }
    return out;
}

// Plik paczki → miejsce u gry; brak, gdy nie obejmuje go żadna reguła tej gry.
std::optional<fs::path> target_of(const GogSaves& g, const std::string& name) {
    Parts parts = split(name);
    if (parts.size() < 2 ||
        std::ranges::any_of(parts, [](const std::string& p) { return p == ".." || p == "."; })) {
        return std::nullopt;
    }
    const auto set = std::ranges::find(g.sets, parts.front(), &GogSaveSet::id);
    parts.erase(parts.begin());
    if (set == g.sets.end() || !covers(set->pattern, 0, parts, 0, true) ||
        std::ranges::any_of(parts, [](const std::string& p) { return runnable(p); })) {
        return std::nullopt;
    }
    // Folder w miejscu pliku i odwrotnie: podmiana skasowałaby cały folder zapisów.
    fs::path out = set->folder;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        out /= common::path_of(parts[i]);
        std::error_code ec;
        const auto kind = fs::status(out, ec).type();
        if (detail::linked(out) || (kind != fs::file_type::not_found &&
                                    (kind == fs::file_type::directory) != (i + 1 < parts.size()))) {
            return std::nullopt;
        }
    }
    return out;
}

const manifest::File* installer_file(const GogSaves& g, const fs::path& file) {
    const std::string rel = slashed(file.lexically_relative(g.game));
    if (g.files == nullptr || rel.empty() || rel.starts_with("..")) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(
        g.files->files, [&](const manifest::File& f) { return folded(f.path) == folded(rel); });
    return it == g.files->files.end() ? nullptr : &*it;
}

// Plik dokładnie taki, jak położył go instalator.
bool untouched(const GogSaves& g, const fs::path& file) {
    const auto* const f = installer_file(g, file);
    if (f == nullptr) {
        return false;
    }
    const auto sha = infra::sha256_file(file);
    return sha && *sha == f->sha256;
}

struct Journal {
    std::string account;
    bool placing = false;  // podmiana przerwana: u gry leży mieszanka, prawdą jest paczka
    std::map<std::string, std::string> files;
    std::map<std::string, std::string> folders;  // zbiór → folder, w którym leżały pliki
};

std::map<std::string, std::string> folders_of(const GogSaves& g) {
    std::map<std::string, std::string> out;
    for (const GogSaveSet& set : g.sets) {
        out.emplace(set.id, same_name(set.folder));
    }
    return out;
}

fs::path place_of(const GogSaves& g) {
    return g.root / "data" / "zapisy-gog" / common::path_of(g.product);
}

fs::path journal_of(const GogSaves& g) {
    fs::path p = place_of(g);
    p += ".json";
    return p;
}

std::expected<std::optional<Journal>, std::string> read(const GogSaves& g) {
    std::error_code ec;
    if (!fs::exists(journal_of(g), ec)) {
        return ec ? std::expected<std::optional<Journal>, std::string>(std::unexpected(ec.message()))
                  : std::nullopt;
    }
    std::ifstream in(journal_of(g), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    boost::system::error_code bad;
    const auto v = json::parse(text, bad);
    const auto* const o = bad ? nullptr : v.if_object();
    const auto* const account = o == nullptr ? nullptr : o->if_contains("account");
    const auto* const files = o == nullptr ? nullptr : o->if_contains("files");
    if (account == nullptr || !account->is_string() || files == nullptr || !files->is_object()) {
        // Bez właściciela nie wolno zgadywać, czyje są pliki.
        return std::unexpected("uszkodzony dziennik zapisów gry: " + common::utf8_of(journal_of(g)));
    }
    Journal j{std::string(account->get_string()), o->contains("placing"), {}, {}};
    for (const auto& f : files->get_object()) {
        if (f.value().is_string()) {
            j.files.emplace(f.key(), f.value().get_string());
        }
    }
    const auto* const folders = o->if_contains("folders");
    if (folders != nullptr && folders->is_object()) {
        for (const auto& f : folders->get_object()) {
            if (f.value().is_string()) {
                j.folders.emplace(f.key(), f.value().get_string());
            }
        }
    }
    return j;
}

Result write(const GogSaves& g, const Journal& j) {
    std::error_code ec;
    fs::create_directories(journal_of(g).parent_path(), ec);
    json::object files;
    for (const auto& [name, print] : j.files) {
        files[name] = print;
    }
    json::object folders;
    for (const auto& [set, folder] : j.folders) {
        folders[set] = folder;
    }
    json::object o{{"account", j.account}, {"files", std::move(files)}, {"folders", std::move(folders)}};
    if (j.placing) {
        o["placing"] = true;
    }
    fs::path part = journal_of(g);
    part += ".tmp";
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out << json::serialize(o);
    out.close();
    if (ec || !out || !flush_file(part) ||
        MoveFileExW(part.c_str(), journal_of(g).c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        return std::unexpected(std::string("dziennik zapisów gry"));
    }
    return {};
}

fs::path bundle_of(const GogSaves& g, const std::string& account) {
    return SaveSync::dir_of(g.root, {account, "gog", "_", g.product});
}

std::expected<std::set<std::string>, std::string> bundle_files(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    if (!fs::exists(dir, ec) && !ec) {
        return out;
    }
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            out.insert(slashed(it->path().lexically_relative(dir)));
        }
    }
    if (ec) {
        return std::unexpected("odczyt paczki zapisów: " + ec.message());
    }
    return out;
}

// Folder kopii tego przebiegu; starsze ponad limit znikają dopiero, gdy powstaje nowa.
class Copies {
public:
    explicit Copies(const GogSaves& g) : all_(place_of(g) / "kopie") {}
    Result keep(const fs::path& file, const std::string& name) {
        if (dir_.empty()) {
            dir_ = all_ / std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::system_clock::now().time_since_epoch())
                                             .count());
        }
        return detail::copy_unit(file, dir_ / common::path_of(name));
    }
    void trim() const {
        if (dir_.empty()) {
            return;
        }
        std::vector<fs::path> old;
        std::error_code ec;
        for (fs::directory_iterator it(all_, ec), end; !ec && it != end; it.increment(ec)) {
            old.push_back(it->path());
        }
        std::ranges::sort(old);
        for (std::size_t i = 0; i + kCopiesKept < old.size(); ++i) {
            fs::remove_all(old[i], ec);
        }
    }

private:
    fs::path all_;
    fs::path dir_;
};

// Rozmiar i czas pliku; `!` = plik z manifestu instalatora. Jego brak albo inna treść to też skutek
// aktualizacji i instalacji, więc nigdy nie znaczy, że zapis usunął gracz.
std::expected<std::string, std::string> stamp_of(const GogSaves& g, const fs::path& file) {
    auto out = detail::print_of(file);
    if (out && installer_file(g, file) != nullptr) {
        out->insert(0, "!");
    }
    return out;
}

}  // namespace

bool gog_own_folder_ok(const fs::path& folder, const ScriptFolders& folders) {
    const std::string s = slashed(folder);
    return folder.is_absolute() && folder.has_relative_path() && split(s).size() > 1 &&
           !whole_folders(folders).contains(folded(s)) && !detail::linked(folder);
}

GogSaveRules gog_save_rules(std::string_view catalog, const std::string& product, const std::string& title,
                            const ScriptFolders& folders, const fs::path& own) {
    GogSaveRules out;
    if (!own.empty()) {
        if (gog_own_folder_ok(own, folders)) {
            out.sets.push_back({kOwnSet, own, {"**"}});
        }
        return out;
    }
    boost::system::error_code ec;
    const auto v = json::parse(catalog, ec);
    const auto* const games = ec ? nullptr : v.if_object();
    const auto* const list = games == nullptr ? nullptr : games->if_contains(product);
    if (list == nullptr || !list->is_array()) {
        return out;
    }
    const auto plain = [](std::string_view s) {
        std::string t = folded(std::string(s));
        std::erase_if(t, [](char c) {
            return static_cast<unsigned char>(c) < 0x80 && (c < 'a' || c > 'z') && (c < '0' || c > '9');
        });
        return t;
    };
    const json::object* game = nullptr;
    int same = 0;
    for (const auto& e : list->get_array()) {
        const auto* const o = e.if_object();
        const auto* const name = o == nullptr ? nullptr : o->if_contains("title");
        if (name == nullptr || !name->is_string()) {
            continue;
        }
        if (list->get_array().size() == 1 || plain(name->get_string()) == plain(title)) {
            game = o;
            ++same;
        }
    }
    if (same != 1) {
        return out;
    }
    out.registry = game->contains("registry");
    const auto* const saves = game->if_contains("saves");
    const auto whole = whole_folders(folders);
    if (saves != nullptr && saves->is_array()) {
        for (const auto& rule : saves->get_array()) {
            auto set = rule.is_string() ? set_of(rule.get_string(), folders, product, whole) : std::nullopt;
            if (set) {
                out.sets.push_back(std::move(*set));
            }
        }
    }
    return out;
}

Result collect_gog_saves(const GogSaves& g, const std::string& account) {
    auto journal = read(g);
    if (!journal) {
        return std::unexpected(journal.error());
    }
    if (*journal && (*journal)->placing) {
        return place_gog_saves(g, (*journal)->account);
    }
    Journal j = *journal ? std::move(**journal) : Journal{account, false, {}, {}};
    const bool fresh = j.files.empty();
    const auto live = live_files(g);
    if (!live) {
        return std::unexpected(live.error());
    }
    if (!*journal) {
        // Właściciel zapisany przed kopiowaniem: po awarii plików nie dostanie następny gracz.
        if (auto r = write(g, j); !r) {
            return r;
        }
    }
    const fs::path bundle = bundle_of(g, j.account);
    const auto folders = folders_of(g);
    Copies copies(g);
    std::map<std::string, std::string> now;
    std::set<std::string> names;  // jak w Windows: zmiana wielkości liter to nie usunięcie
    std::set<std::string> alive;  // zbiory, w których jest coś poza plikami instalatora
    std::error_code ec;
    for (const auto& [name, file] : *live) {
        auto stamp = stamp_of(g, file);
        if (!stamp) {
            return std::unexpected(stamp.error());
        }
        const bool factory = untouched(g, file);
        if (!factory) {
            alive.insert(name.substr(0, name.find('/')));
        }
        const auto known = j.files.find(name);
        if (!factory && (known == j.files.end() || known->second != *stamp || stamp->starts_with('!'))) {
            const fs::path to = bundle / common::path_of(name);
            if (fresh && fs::exists(to, ec)) {
                if (auto r = copies.keep(to, name); !r) {
                    return r;
                }
            }
            if (auto r = detail::copy_unit(file, to); !r) {
                return r;
            }
        }
        names.insert(same_name(common::path_of(name)));
        now.emplace(name, std::move(*stamp));
    }
    for (const auto& [name, stamp] : j.files) {
        // Zbiór bez plików gracza to usunięta gra albo nowa instalacja, a inny folder to zmiana ustawienia.
        const std::string set = name.substr(0, name.find('/'));
        const auto was = j.folders.find(set);
        const auto is = folders.find(set);
        const fs::path kept = bundle / common::path_of(name);
        if (names.contains(same_name(common::path_of(name))) || !alive.contains(set) ||
            stamp.starts_with('!') || was == j.folders.end() || is == folders.end() ||
            was->second != is->second || !fs::exists(kept, ec)) {
            continue;
        }
        if (auto r = copies.keep(kept, name); !r) {
            return r;
        }
        if (auto r = detail::remove_unit(kept); !r) {
            return r;
        }
    }
    copies.trim();
    j.files = std::move(now);
    j.folders = folders;
    return write(g, j);
}

std::optional<std::string> gog_saves_owner(const GogSaves& g) {
    const auto journal = read(g);
    return journal && *journal ? std::optional((*journal)->account) : std::nullopt;
}

Result set_aside_gog_saves(const GogSaves& g) {
    Copies copies(g);
    for (const manifest::File& f : g.files->files) {
        const fs::path file = g.game / common::path_of(f.path);
        std::error_code ec;
        if (!fs::is_regular_file(file, ec) || detail::linked(file)) {
            continue;
        }
        const bool save = std::ranges::any_of(g.sets, [&](const GogSaveSet& set) {
            const std::string rel = slashed(file.lexically_relative(set.folder));
            return !rel.empty() && !rel.starts_with("..") && covers(set.pattern, 0, split(rel), 0, true);
        });
        if (save && !untouched(g, file)) {
            if (auto r = copies.keep(file, f.path); !r) {
                return r;
            }
        }
    }
    copies.trim();
    return {};
}

Result place_gog_saves(const GogSaves& g, const std::string& account) {
    const auto live = live_files(g);
    if (!live) {
        return std::unexpected(live.error());
    }
    const fs::path bundle = bundle_of(g, account);
    const auto wanted = bundle_files(bundle);
    if (!wanted) {
        return std::unexpected(wanted.error());
    }
    const fs::path originals = place_of(g) / "oryginalne";
    std::error_code ec;
    // Bez dziennika albo po przerwanej podmianie nie wiadomo, co jest w czyjej paczce: wtedy każdy plik ma
    // kopię.
    const auto before = read(g);
    if (!before) {
        return std::unexpected(before.error());
    }
    const auto taken = *before ? (*before)->files : std::map<std::string, std::string>{};
    const auto collected = [&](const std::string& name, const std::string& stamp) {
        const auto it = taken.find(name);
        return it != taken.end() && it->second == stamp;
    };
    Journal j{account, true, {}, folders_of(g)};
    if (auto r = write(g, j); !r) {
        return r;
    }
    Copies copies(g);
    std::set<std::string> theirs;  // miejsca u gry; bez wielkości liter, jak w Windows
    for (const std::string& name : *wanted) {
        const auto to = target_of(g, name);
        if (!to) {
            continue;  // reguła, której ten komputer nie ma; plik zostaje w paczce
        }
        theirs.insert(same_name(*to));
        const fs::path from = bundle / common::path_of(name);
        const bool there = fs::exists(*to, ec);
        const auto want = detail::print_of(from);
        const auto have = there ? detail::print_of(*to) : std::expected<std::string, std::string>("");
        if (!want || !have) {
            return std::unexpected(want ? have.error() : want.error());
        }
        if (*want == *have) {
            continue;
        }
        if (there) {
            const auto stamp = stamp_of(g, *to);
            Result kept;
            if (untouched(g, *to)) {
                kept = detail::copy_unit(*to, originals / common::path_of(name));
            } else if (!stamp || !collected(name, *stamp)) {
                kept = copies.keep(*to, name);
            }
            if (!kept) {
                return kept;
            }
        }
        if (auto r = detail::copy_unit(from, *to); !r) {
            return r;
        }
    }
    for (const auto& [name, file] : *live) {
        if (theirs.contains(same_name(file))) {
            continue;
        }
        const fs::path original = originals / common::path_of(name);
        const auto* const installed = installer_file(g, file);
        if (installed != nullptr) {
            if (untouched(g, file)) {
                if (auto r = fs::exists(original, ec) ? Result{} : detail::copy_unit(file, original); !r) {
                    return r;
                }
                continue;
            }
            const auto sha = infra::sha256_file(original);
            if (!sha || *sha != installed->sha256) {
                continue;  // gra może tego pliku potrzebować, a pierwotnego nie ma skąd wziąć
            }
        }
        const auto stamp = stamp_of(g, file);
        if (!stamp || !collected(name, *stamp)) {
            if (auto r = copies.keep(file, name); !r) {
                return r;
            }
        }
        if (auto r = installed != nullptr ? detail::copy_unit(original, file) : detail::remove_unit(file);
            !r) {
            return r;
        }
    }
    copies.trim();
    const auto now = live_files(g);
    if (!now) {
        return std::unexpected(now.error());
    }
    for (const auto& [name, file] : *now) {
        auto stamp = stamp_of(g, file);
        if (!stamp) {
            return std::unexpected(stamp.error());
        }
        j.files.emplace(name, std::move(*stamp));
    }
    j.placing = false;
    return write(g, j);
}

}  // namespace es::cli::app
