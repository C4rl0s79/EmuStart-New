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
    static constexpr std::array<std::string_view, 24> kExt{
        ".exe", ".dll", ".com", ".bat", ".cmd", ".scr", ".pif", ".cpl", ".msi", ".ps1", ".psm1", ".vbs",
        ".vbe", ".js",  ".jse", ".wsf", ".hta", ".lnk", ".url", ".reg", ".jar", ".sys", ".ocx",  ".asi"};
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
        if (detail::linked(it->path()) || name.ends_with(".tmp")) {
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
        } else if (whole && !runnable(name)) {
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
    fs::path out = set->folder;
    for (const std::string& p : parts) {
        out /= common::path_of(p);
        if (detail::linked(out)) {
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
};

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
    Journal j{std::string(account->get_string()), o->contains("placing"), {}};
    for (const auto& f : files->get_object()) {
        if (f.value().is_string()) {
            j.files.emplace(f.key(), f.value().get_string());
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
    json::object o{{"account", j.account}, {"files", std::move(files)}};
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

std::expected<std::string, std::string> print(const fs::path& file) {
    return detail::print_of(file);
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
    const bool first = !*journal;
    Journal j = first ? Journal{account, false, {}} : std::move(**journal);
    const auto live = live_files(g);
    if (!live) {
        return std::unexpected(live.error());
    }
    const fs::path bundle = bundle_of(g, j.account);
    Copies copies(g);
    std::map<std::string, std::string> now;
    std::set<std::string> alive;  // zbiory, w których coś jest
    std::error_code ec;
    for (const auto& [name, file] : *live) {
        alive.insert(name.substr(0, name.find('/')));
        auto stamp = print(file);
        if (!stamp) {
            return std::unexpected(stamp.error());
        }
        const auto known = j.files.find(name);
        if ((known == j.files.end() || known->second != *stamp) && !untouched(g, file)) {
            const fs::path to = bundle / common::path_of(name);
            if (first && fs::exists(to, ec)) {
                if (auto r = copies.keep(to, name); !r) {
                    return r;
                }
            }
            if (auto r = detail::copy_unit(file, to); !r) {
                return r;
            }
        }
        now.emplace(name, std::move(*stamp));
    }
    for (const auto& [name, stamp] : j.files) {
        // Pusty zbiór to odłączony dysk albo usunięta gra, a plik instalatora usuwa deinstalacja: to nie
        // gracz.
        const auto place = target_of(g, name);
        const fs::path kept = bundle / common::path_of(name);
        if (now.contains(name) || !alive.contains(name.substr(0, name.find('/'))) || !place ||
            installer_file(g, *place) != nullptr || !fs::exists(kept, ec)) {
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
    return write(g, j);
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
    Journal j{account, true, {}};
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
        theirs.insert(folded(slashed(*to)));
        const fs::path from = bundle / common::path_of(name);
        const bool there = fs::exists(*to, ec);
        const auto want = print(from);
        const auto have = there ? print(*to) : std::expected<std::string, std::string>("");
        if (!want || !have) {
            return std::unexpected(want ? have.error() : want.error());
        }
        if (*want == *have) {
            continue;
        }
        if (there) {
            const bool original = untouched(g, *to);
            if (auto r = original ? detail::copy_unit(*to, originals / common::path_of(name))
                                  : copies.keep(*to, name);
                !r) {
                return r;
            }
        }
        if (auto r = detail::copy_unit(from, *to); !r) {
            return r;
        }
    }
    for (const auto& [name, file] : *live) {
        if (theirs.contains(folded(slashed(file)))) {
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
        if (auto r = copies.keep(file, name); !r) {
            return r;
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
        auto stamp = print(file);
        if (!stamp) {
            return std::unexpected(stamp.error());
        }
        j.files.emplace(name, std::move(*stamp));
    }
    j.placing = false;
    return write(g, j);
}

}  // namespace es::cli::app
