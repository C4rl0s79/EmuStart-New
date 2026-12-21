#include "es/srv/emu/rom_indexer.hpp"

#include "es/common/path.hpp"
#include "es/srv/emu/rom_rules.hpp"

#include <windows.h>
// po windows.h
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace es::srv::emu {

namespace {

namespace fs = std::filesystem;

std::uint32_t crc32_update(std::uint32_t crc, const std::uint8_t* data, std::size_t len) noexcept {
    static const auto kTable = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0U ? (c >> 1U) ^ 0xEDB88320U : (c >> 1U);
            }
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        c = kTable[(c ^ data[i]) & 0xFFU] ^ (c >> 8U);
    }
    return ~c;
}

}  // namespace

std::expected<NtfsFileMeta, std::string> inspect_ntfs_file(const fs::path& path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return std::unexpected("inspect_ntfs_file: CreateFileW failed");
    }
    struct Closer {
        HANDLE handle = nullptr;
        ~Closer() {
            if (handle != nullptr) {
                CloseHandle(handle);
            }
        }
    } closer{h};

    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    FILE_ID_INFO id_info{};
    if (GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic) == 0 ||
        GetFileInformationByHandleEx(h, FileStandardInfo, &standard, sizeof standard) == 0 ||
        GetFileInformationByHandleEx(h, FileIdInfo, &id_info, sizeof id_info) == 0) {
        return std::unexpected("inspect_ntfs_file: GetFileInformationByHandleEx failed");
    }
    NtfsFileMeta out;
    out.vol_serial = id_info.VolumeSerialNumber;
    std::memcpy(out.file_id.data(), id_info.FileId.Identifier, 16);
    out.size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
    // Windows FILETIME (100 ns od 1601) -> ns.
    out.mtime_ns = static_cast<std::int64_t>(basic.LastWriteTime.QuadPart) * 100LL;
    out.links = standard.NumberOfLinks;
    out.is_reparse = (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    return out;
}

std::expected<RomFileHashes, std::string> hash_file_once(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected("hash_file_once: nie można otworzyć pliku");
    }
    RomFileHashes out;
    crypto::Sha1 sha1;
    crypto::Sha256 sha256;
    std::vector<std::uint8_t> buf(kRomChunkBytes);
    while (in) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));  // NOLINT
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            break;
        }
        const std::span<const std::uint8_t> slice(buf.data(), got);
        out.crc32 = crc32_update(out.crc32, buf.data(), got);
        sha1.update(slice);
        sha256.update(slice);
        out.chunks.push_back(crypto::sha256(slice));
    }
    if (in.bad()) {
        return std::unexpected("hash_file_once: błąd odczytu");
    }
    out.sha1 = sha1.finalize();
    out.sha256 = sha256.finalize();
    return out;
}

namespace {

using Unlock = std::function<void(const std::function<void()>&)>;

struct Listed {
    std::string rel;  // względem korzenia, separator `/`
    NtfsFileMeta meta;
};

struct DirNode {
    std::string rel;  // względem korzenia, bez końcowego `/`; pusty = korzeń
    std::string name;
};

constexpr int kMaxDepth = 12;
constexpr std::size_t kMaxSheetBytes = std::size_t{64} * 1024U;

std::string utf8(std::wstring_view w) {
    return common::utf8_of(fs::path(std::wstring(w)));
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string join_rel(std::string_view dir, std::string_view name) {
    return dir.empty() ? std::string(name) : std::string(dir) + "/" + std::string(name);
}

// Jeden katalog: wpisy z FileId, rozmiarem i datą jednym wywołaniem na paczkę (bez otwierania plików).
bool list_dir(const fs::path& dir, std::uint64_t vol, std::string_view rel, std::vector<Listed>& files,
              std::vector<DirNode>& dirs, std::uint64_t& reparse) {
    HANDLE h = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    struct Closer {
        HANDLE handle;
        ~Closer() { CloseHandle(handle); }
    } closer{h};
    alignas(8) std::array<std::byte, std::size_t{64} * 1024U> buf{};
    FILE_INFO_BY_HANDLE_CLASS cls = FileIdExtdDirectoryRestartInfo;
    for (;;) {
        if (GetFileInformationByHandleEx(h, cls, buf.data(), static_cast<DWORD>(buf.size())) == 0) {
            return GetLastError() == ERROR_NO_MORE_FILES;
        }
        cls = FileIdExtdDirectoryInfo;
        for (std::size_t off = 0;;) {
            const auto* e = reinterpret_cast<const FILE_ID_EXTD_DIR_INFO*>(buf.data() + off);  // NOLINT
            const std::wstring_view name(e->FileName, e->FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                if ((e->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                    ++reparse;  // dowiązania i junction pomijane (T-57)
                } else if ((e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    const std::string n = utf8(name);
                    dirs.push_back({join_rel(rel, n), n});
                } else {
                    Listed f;
                    f.rel = join_rel(rel, utf8(name));
                    f.meta.vol_serial = vol;
                    std::memcpy(f.meta.file_id.data(), e->FileId.Identifier, 16);
                    f.meta.size = static_cast<std::uint64_t>(e->EndOfFile.QuadPart);
                    f.meta.mtime_ns = static_cast<std::int64_t>(e->LastWriteTime.QuadPart) * 100LL;
                    files.push_back(std::move(f));
                }
            }
            if (e->NextEntryOffset == 0) {
                break;
            }
            off += e->NextEntryOffset;
        }
    }
}

std::optional<std::uint64_t> volume_serial(const fs::path& dir) {
    HANDLE h =
        CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    FILE_ID_INFO id{};
    const bool ok = GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id) != 0;
    CloseHandle(h);
    return ok ? std::optional(id.VolumeSerialNumber) : std::nullopt;
}

// Cały korzeń (głębokość do kMaxDepth): pliki i katalogi.
bool walk_root(const fs::path& root, std::vector<Listed>& files, std::vector<DirNode>& all_dirs,
               std::uint64_t& reparse, const std::function<void(std::uint64_t)>& on_progress) {
    const auto vol = volume_serial(root);
    if (!vol) {
        return false;
    }
    std::vector<std::pair<DirNode, int>> stack{{DirNode{"", ""}, 0}};
    std::uint64_t last = 0;
    while (!stack.empty()) {
        auto [node, depth] = std::move(stack.back());
        stack.pop_back();
        std::vector<DirNode> sub;
        const fs::path dir = node.rel.empty() ? root : root / common::path_of(node.rel);
        if (!list_dir(dir, *vol, node.rel, files, sub, reparse) && node.rel.empty()) {
            return false;
        }
        for (DirNode& d : sub) {
            all_dirs.push_back(d);
            if (depth + 1 < kMaxDepth) {
                stack.emplace_back(std::move(d), depth + 1);
            }
        }
        if (on_progress && files.size() >= last + 2000) {
            last = files.size();
            on_progress(last);
        }
    }
    return true;
}

std::set<std::string> ext_set(const SystemDef& s) {
    std::set<std::string> out;
    std::string cur;
    for (const char c : s.exts + ",") {
        if (c == ',') {
            if (!cur.empty()) {
                out.insert(lower(cur));
            }
            cur.clear();
        } else if (c != ' ' && c != '.') {
            cur.push_back(c);
        }
    }
    return out;
}

std::string ext_of(std::string_view rel) {
    const auto slash = rel.rfind('/');
    const auto dot = rel.rfind('.');
    return dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)
               ? std::string()
               : lower(rel.substr(dot + 1));
}

std::string parent_of(std::string_view rel) {
    const auto slash = rel.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(rel.substr(0, slash));
}

std::string name_of(std::string_view rel) {
    const auto slash = rel.rfind('/');
    return std::string(slash == std::string_view::npos ? rel : rel.substr(slash + 1));
}

std::vector<std::string> words(std::string_view ln) {
    std::vector<std::string> parts;
    std::size_t p = 0;
    while (p < ln.size()) {
        const auto s = ln.find_first_not_of(" \t", p);
        if (s == std::string_view::npos) {
            break;
        }
        const auto e = ln.find_first_of(" \t", s);
        parts.emplace_back(ln.substr(s, e == std::string_view::npos ? std::string_view::npos : e - s));
        p = e == std::string_view::npos ? ln.size() : e;
    }
    return parts;
}

// Pliki wskazane przez `.m3u`, `.cue` albo `.gdi` (ścieżki względne do katalogu arkusza; scanner.py
// `_sheet_refs`). Czytane najwyżej 64 KiB.
std::vector<std::string> sheet_refs(const fs::path& path, std::string_view ext) {
    std::ifstream in(path, std::ios::binary);
    std::string text(kMaxSheetBytes, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    std::vector<std::string> refs;
    std::size_t from = 0;
    bool first = true;
    while (from < text.size()) {
        const auto nl = text.find('\n', from);
        std::string ln = text.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
        from = nl == std::string::npos ? text.size() : nl + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) {
            ln.pop_back();
        }
        const auto start = ln.find_first_not_of(" \t");
        ln = start == std::string::npos ? std::string() : ln.substr(start);
        if (ext == "m3u") {
            if (!ln.empty() && ln.front() != '#') {
                refs.push_back(ln);
            }
        } else if (ext == "cue") {
            if (lower(ln.substr(0, 5)) == "file ") {
                const std::string rest = ln.substr(5);
                if (!rest.empty() && rest.front() == '"') {
                    if (const auto q = rest.find('"', 1); q != std::string::npos) {
                        refs.push_back(rest.substr(1, q - 1));
                    }
                } else if (const auto sp = rest.find(' '); sp != std::string::npos) {
                    refs.push_back(rest.substr(0, sp));
                }
            }
        } else if (ext == "gdi" && !first && !ln.empty()) {
            if (const auto q = ln.find('"'); q != std::string::npos) {
                if (const auto q2 = ln.find('"', q + 1); q2 != std::string::npos) {
                    refs.push_back(ln.substr(q + 1, q2 - q - 1));
                }
            } else if (const auto parts = words(ln); parts.size() >= 5) {
                refs.push_back(parts[4]);
            }
        }
        first = false;
    }
    return refs;
}

// Normalizacja `katalog/odwołanie` (`.`, `..`, `\`) do klucza małymi literami.
std::string norm_key(std::string_view dir, std::string_view ref) {
    std::string joined = join_rel(dir, ref);
    std::ranges::replace(joined, '\\', '/');
    std::vector<std::string> out;
    std::size_t from = 0;
    while (from <= joined.size()) {
        const auto sl = joined.find('/', from);
        std::string part = joined.substr(from, sl == std::string::npos ? std::string::npos : sl - from);
        from = sl == std::string::npos ? joined.size() + 1 : sl + 1;
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (!out.empty()) {
                out.pop_back();
            }
            continue;
        }
        out.push_back(std::move(part));
    }
    std::string key;
    for (const auto& p : out) {
        key += (key.empty() ? "" : "/") + lower(p);
    }
    return key;
}

struct FoundGame {
    std::string rel;                 // ścieżka gry w katalogu systemu
    std::vector<std::string> files;  // względem korzenia
    bool multidisc = false;
    std::string set_name;
};

// Pliki jednego katalogu systemu → gry (scanner.py `_group_files` i `_folder_games`).
std::vector<FoundGame> games_of(const fs::path& root, const std::string& sys_rel,
                                const std::vector<const Listed*>& files, const std::set<std::string>& exts,
                                const std::string& system_id) {
    const std::size_t cut = sys_rel.size() + 1;
    const auto local = [&](const Listed* f) { return f->rel.substr(cut); };
    std::vector<FoundGame> out;
    std::vector<ScanUnit> units;
    if (exts.contains("folder")) {
        std::map<std::string, std::vector<std::string>> folders;
        for (const Listed* f : files) {
            const std::string l = local(f);
            if (const auto sl = l.find('/'); sl != std::string::npos) {
                folders[l.substr(0, sl)].push_back(f->rel);
            } else if (exts.contains(ext_of(l))) {
                units.push_back({l, {f->rel}});
            }
        }
        for (auto& [name, fl] : folders) {
            out.push_back({name, std::move(fl), false, {}});
        }
    } else {
        std::unordered_map<std::string, const Listed*> by_key;
        for (const Listed* f : files) {
            by_key.emplace(lower(local(f)), f);
        }
        std::set<std::string> covered;
        for (const std::string_view sheet : {"m3u", "cue", "gdi"}) {
            if (!exts.contains(std::string(sheet)) && sheet != "cue") {
                continue;
            }
            for (const Listed* f : files) {
                const std::string l = local(f);
                if (ext_of(l) != sheet || covered.contains(lower(l))) {
                    continue;
                }
                std::vector<std::string> parts{f->rel};
                covered.insert(lower(l));
                const auto take = [&](const std::string& sheet_local, std::string_view kind) {
                    std::vector<std::string> nested;
                    for (const std::string& ref :
                         sheet_refs(root / common::path_of(join_rel(sys_rel, sheet_local)), kind)) {
                        const auto hit = by_key.find(norm_key(parent_of(sheet_local), ref));
                        if (hit == by_key.end() || covered.contains(hit->first)) {
                            continue;
                        }
                        covered.insert(hit->first);
                        parts.push_back(hit->second->rel);
                        if (kind == "m3u" && ext_of(hit->first) == "cue") {
                            nested.push_back(local(hit->second));  // płyta z m3u ma własny .cue z .bin-ami
                        }
                    }
                    return nested;
                };
                for (const std::string& cue : take(l, sheet)) {
                    std::ignore = take(cue, "cue");
                }
                if (sheet == "m3u") {
                    out.push_back({l, std::move(parts), false, {}});
                } else {
                    units.push_back({l, std::move(parts)});
                }
            }
        }
        for (const Listed* f : files) {
            const std::string l = local(f);
            if (!covered.contains(lower(l)) && exts.contains(ext_of(l)) &&
                std::ranges::count(l, '/') <= 3) {  // NXT `_walk(max_depth=3)`
                units.push_back({l, {f->rel}});
            }
        }
    }
    for (MergedRom& m : merge_discs(units, system_id)) {
        out.push_back({std::move(m.rel), std::move(m.files), m.multidisc, std::move(m.set_name)});
    }
    return out;
}

struct SystemDir {
    std::string rel;
    std::string system_id;
    std::string pool;       // kolekcja tłumaczeń: język albo „+dopisek”; pusty = zwykły folder
    std::string pool_name;  // nazwa folderu kolekcji (w kluczu wersji)
};

// Foldery systemów korzenia (scanner.py `collect_systems`): nazwa folderu (ES, No-Intro, Redump, libretro),
// „korzeń + folder” (WHDLoad „Games”), kolekcje tłumaczeń (sam korzeń albo jego folder `[T-En] …`).
std::vector<SystemDir> system_dirs(const fs::path& root, const std::vector<DirNode>& dirs,
                                   const SystemsCatalog& systems, std::vector<std::string>& unknown) {
    const std::string root_name = common::utf8_of(root.filename());
    std::vector<std::pair<DirNode, std::string>> top;  // (katalog, nazwa nadrzędnego)
    for (const DirNode& d : dirs) {
        if (d.rel.find('/') != std::string::npos) {
            continue;
        }
        if (is_translation_pool(d.name) && !match_folder(systems, strip_pool_tag(d.name))) {
            for (const DirNode& c : dirs) {
                if (parent_of(c.rel) == d.rel) {
                    top.emplace_back(c, d.name);
                }
            }
        } else {
            top.emplace_back(d, root_name);
        }
    }
    std::vector<SystemDir> out;
    for (const auto& [d, parent] : top) {
        auto es = match_folder(systems, d.name);
        if (!es) {
            es = match_folder(systems, root_name + " " + d.name);
        }
        const bool pool = is_translation_pool(d.name) || is_translation_pool(parent);
        if (!es && pool) {
            es = split_system(systems, d.name).first;
        }
        if (!es) {
            unknown.push_back(d.rel);
            continue;
        }
        out.push_back({d.rel, *es, pool ? pool_trans(systems, d.name, parent) : std::string(),
                       pool ? d.name : std::string()});
    }
    std::ranges::sort(out,
                      [](const SystemDir& a, const SystemDir& b) { return lower(a.rel) < lower(b.rel); });
    std::ranges::sort(unknown);
    return out;
}

template <class... A>
bool exec(db::Database& db, db::Sql sql, const A&... args) {
    auto st = db.prepare(sql);
    if (!st) {
        return false;
    }
    int i = 0;
    bool ok = true;
    const auto bind = [&](const auto& v) {
        ++i;
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_integral_v<T>) {
            ok = ok && st->bind_int(i, static_cast<std::int64_t>(v)).has_value();
        } else {
            ok = ok && st->bind_text(i, std::string_view(v)).has_value();
        }
    };
    (bind(args), ...);
    return ok && st->step().has_value();
}

std::string json_strings(const std::vector<std::string>& items) {
    std::string out = "[";
    for (const std::string& u : items) {
        out += out.size() > 1 ? ",\"" : "\"";
        for (const char c : u) {
            if (c == '"' || c == '\\') {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        out += "\"";
    }
    return out + "]";
}

}  // namespace

std::expected<ScanStats, std::string> scan_rom_root(
    db::Database& db, std::int64_t root_id, const fs::path& root_path, const SystemsCatalog& systems,
    std::int64_t now_ms, const std::function<void(std::uint64_t seen)>& on_progress, const Unlock& unlocked) {
    const auto run_unlocked = [&](const std::function<void()>& fn) {
        if (unlocked) {
            unlocked(fn);
        } else {
            fn();
        }
    };
    ScanStats stats;
    std::vector<Listed> files;
    std::vector<DirNode> dirs;
    std::vector<std::pair<SystemDir, std::vector<FoundGame>>> found;
    bool walked = false;
    run_unlocked([&] {
        walked = walk_root(root_path, files, dirs, stats.skipped_reparse, on_progress);
        if (!walked) {
            return;
        }
        const auto sys_dirs = system_dirs(root_path, dirs, systems, stats.unknown);
        std::unordered_map<std::string, std::vector<const Listed*>> by_dir;
        for (const Listed& f : files) {
            for (const SystemDir& s : sys_dirs) {
                if (f.rel.size() > s.rel.size() && f.rel[s.rel.size()] == '/' && f.rel.starts_with(s.rel)) {
                    by_dir[s.rel].push_back(&f);
                    break;
                }
            }
        }
        for (const SystemDir& s : sys_dirs) {
            const SystemDef* def = systems.find(s.system_id);
            found.emplace_back(
                s, games_of(root_path, s.rel, by_dir[s.rel],
                            def != nullptr ? ext_set(*def) : std::set<std::string>{}, s.system_id));
        }
    });
    if (!walked) {
        return std::unexpected("skan ROM-ów: katalog niedostępny: " + common::utf8_of(root_path));
    }
    stats.paths_seen = files.size();

    auto find_obj =
        db.prepare("SELECT id, size, mtime_ns FROM file_objects WHERE vol_serial = ?1 AND file_id = ?2");
    auto insert_obj = db.prepare(
        "INSERT INTO file_objects(vol_serial, file_id, size, mtime_ns, state, indexed_at) "
        "VALUES(?1, ?2, ?3, ?4, 'changed', ?5)");
    auto changed_obj = db.prepare(
        "UPDATE file_objects SET size=?1, mtime_ns=?2, sha256=NULL, crc32=NULL, sha1=NULL, state='changed', "
        "indexed_at=?3 WHERE id=?4");
    auto upsert_path = db.prepare(
        "INSERT INTO root_file_paths(root_id, rel_path, object_id, seen_at) VALUES(?1, ?2, ?3, ?4) "
        "ON CONFLICT(root_id, rel_path) DO UPDATE SET object_id=excluded.object_id, "
        "seen_at=excluded.seen_at");
    if (!find_obj || !insert_obj || !changed_obj || !upsert_path) {
        return std::unexpected("skan ROM-ów: prepare");
    }
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected("skan ROM-ów: begin");
    }
    std::unordered_map<std::string, std::int64_t> object_of;  // rel → file_objects.id
    std::unordered_map<std::string, std::uint64_t> size_of;
    std::map<std::pair<std::uint64_t, std::array<std::byte, 16>>, std::int64_t> seen_ids;
    for (const Listed& f : files) {
        const auto key = std::make_pair(f.meta.vol_serial, f.meta.file_id);
        std::int64_t id = 0;
        if (const auto it = seen_ids.find(key); it != seen_ids.end()) {
            id = it->second;  // drugi link tego samego pliku (hardlink)
            ++stats.objects_reused;
        } else {
            if (!find_obj->reset() || !find_obj->bind_int(1, static_cast<std::int64_t>(f.meta.vol_serial)) ||
                !find_obj->bind_blob(2, f.meta.file_id)) {
                return std::unexpected("skan ROM-ów: find");
            }
            const auto row = find_obj->step();
            if (!row) {
                return std::unexpected("skan ROM-ów: find");
            }
            const bool known = *row;
            const bool same = known && find_obj->column_int(1) == static_cast<std::int64_t>(f.meta.size) &&
                              find_obj->column_int(2) == f.meta.mtime_ns;
            id = known ? find_obj->column_int(0) : 0;
            if (!find_obj->reset()) {
                return std::unexpected("skan ROM-ów: find");
            }
            if (same) {
                ++stats.objects_reused;
            } else if (known) {
                ++stats.objects_changed;
                if (!changed_obj->reset() ||
                    !changed_obj->bind_int(1, static_cast<std::int64_t>(f.meta.size)) ||
                    !changed_obj->bind_int(2, f.meta.mtime_ns) || !changed_obj->bind_int(3, now_ms) ||
                    !changed_obj->bind_int(4, id) || !changed_obj->step()) {
                    return std::unexpected("skan ROM-ów: zmieniony plik");
                }
            } else {
                if (!insert_obj->reset() ||
                    !insert_obj->bind_int(1, static_cast<std::int64_t>(f.meta.vol_serial)) ||
                    !insert_obj->bind_blob(2, f.meta.file_id) ||
                    !insert_obj->bind_int(3, static_cast<std::int64_t>(f.meta.size)) ||
                    !insert_obj->bind_int(4, f.meta.mtime_ns) || !insert_obj->bind_int(5, now_ms) ||
                    !insert_obj->step()) {
                    return std::unexpected("skan ROM-ów: nowy plik");
                }
                id = db.last_insert_rowid();
                ++stats.objects_new;
            }
            seen_ids.emplace(key, id);
        }
        object_of.emplace(f.rel, id);
        size_of.emplace(f.rel, f.meta.size);
        if (!upsert_path->reset() || !upsert_path->bind_int(1, root_id) ||
            !upsert_path->bind_text(2, f.rel) || !upsert_path->bind_int(3, id) ||
            !upsert_path->bind_int(4, now_ms) || !upsert_path->step()) {
            return std::unexpected("skan ROM-ów: ścieżka");
        }
    }

    // Gry i wersje. Klucz wersji: system + ścieżka w katalogu systemu (z folderem kolekcji tłumaczeń).
    auto variant_by_key = db.prepare("SELECT id, root_id FROM rom_variants WHERE scan_key = ?1");
    auto other_root_object = db.prepare(
        "SELECT 1 FROM rom_files f JOIN rom_variants v ON v.id = f.variant_id "
        "WHERE f.object_id = ?1 AND v.system_id = ?2 AND v.root_id <> ?3 AND v.root_id < ?3 LIMIT 1");
    auto game_by_title = db.prepare(
        "SELECT g.id FROM rom_variants v JOIN games g ON g.id = v.game_id "
        "WHERE v.system_id = ?1 AND v.base_title = ?2 AND g.source = 'emu' LIMIT 1");
    if (!variant_by_key || !other_root_object || !game_by_title) {
        return std::unexpected("skan ROM-ów: prepare gier");
    }
    for (const auto& [sys, games] : found) {
        // Gra wskazuje system kluczem obcym: system z katalogu dopisany, gdy zasilanie przy starcie go nie
        // dało.
        if (const SystemDef* def = systems.find(sys.system_id);
            def != nullptr &&
            !exec(db,
                  "INSERT OR IGNORE INTO systems(id, name, family, kind, exts, libretro_db, "
                  "launchbox_platform, data_rev) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, 0)",
                  def->id, def->name, def->family, def->kind, def->exts, def->libretro_db,
                  def->launchbox_platform)) {
            return std::unexpected("skan ROM-ów: system");
        }
        const bool arcade = systems.family_of(sys.system_id) == "arcade";
        const bool whd = sys.system_id == "amigawhdgames" || sys.system_id == "amigawhddemos";
        for (const FoundGame& g : games) {
            const std::string key =
                sys.system_id + "/" + lower(sys.pool_name.empty() ? g.rel : sys.pool_name + "/" + g.rel);
            if (!variant_by_key->reset() || !variant_by_key->bind_text(1, key)) {
                return std::unexpected("skan ROM-ów: wersja");
            }
            auto row = variant_by_key->step();
            if (!row) {
                return std::unexpected("skan ROM-ów: wersja");
            }
            std::optional<std::int64_t> vid;
            bool earlier_root = false;
            if (*row) {
                earlier_root = !variant_by_key->column_is_null(1) && variant_by_key->column_int(1) < root_id;
                vid = variant_by_key->column_int(0);
            }
            if (!variant_by_key->reset()) {
                return std::unexpected("skan ROM-ów: wersja");
            }
            if (earlier_root) {
                continue;  // ta sama ścieżka we wcześniejszym korzeniu wygrywa (NXT `rom_roots`)
            }
            const auto first = object_of.find(g.files.front());
            if (first == object_of.end()) {
                continue;
            }
            // Ten sam plik (hardlink) jest już grą tego systemu we wcześniejszym korzeniu: to ta sama gra.
            if (!other_root_object->reset() || !other_root_object->bind_int(1, first->second) ||
                !other_root_object->bind_text(2, sys.system_id) || !other_root_object->bind_int(3, root_id)) {
                return std::unexpected("skan ROM-ów: hardlink");
            }
            row = other_root_object->step();
            if (!row) {
                return std::unexpected("skan ROM-ów: hardlink");
            }
            const bool duplicate = *row;
            if (!other_root_object->reset()) {
                return std::unexpected("skan ROM-ów: hardlink");
            }
            if (duplicate) {
                continue;
            }
            std::string name = g.multidisc && !g.set_name.empty() ? g.set_name : name_of(g.rel);
            if (const std::string e = ext_of(name);
                !e.empty() && e.size() <= 4 && name.size() > e.size() + 1) {
                name.resize(name.size() - e.size() - 1);
            }
            std::string title = name;
            if (whd) {
                auto [t, tags] = whd_title(name, sys.system_id == "amigawhddemos");
                name = t;
                if (!tags.empty()) {
                    name.append(" ").append(tags);
                }
                title = t;
            } else if (!arcade) {
                title = split_title(name).first;
            }
            if (title.empty()) {
                title = name;
            }
            // shortcut: arcade ma nazwę setu jako tytuł (np. `sf2`), pełne nazwy z MAME/DAT w kroku DatIndex.
            const std::string base = arcade ? lower(name) : base_title(name);
            std::string trans = sys.pool;
            if (trans.empty() && is_translation(name)) {
                trans = translation_lang(name);
                if (trans.empty()) {
                    trans = "?";
                }
            }
            std::uint64_t size = 0;
            for (const std::string& rel : g.files) {
                if (const auto it = size_of.find(rel); it != size_of.end()) {
                    size += it->second;
                }
            }
            if (!game_by_title->reset() || !game_by_title->bind_text(1, sys.system_id) ||
                !game_by_title->bind_text(2, base)) {
                return std::unexpected("skan ROM-ów: gra");
            }
            row = game_by_title->step();
            if (!row) {
                return std::unexpected("skan ROM-ów: gra");
            }
            std::int64_t game_id = *row ? game_by_title->column_int(0) : 0;
            if (!game_by_title->reset()) {
                return std::unexpected("skan ROM-ów: gra");
            }
            if (game_id == 0) {
                if (!exec(db,
                          "INSERT INTO games(source, system_id, title, sort_title, flags, rev, updated_at, "
                          "deleted) "
                          "VALUES('emu', ?1, ?2, ?3, 0, 0, ?4, 0)",
                          sys.system_id, title, lower(title), now_ms)) {
                    return std::unexpected("skan ROM-ów: zapis gry");
                }
                game_id = db.last_insert_rowid();
            } else if (!exec(db, "UPDATE games SET deleted = 0, updated_at = ?1 WHERE id = ?2", now_ms,
                             game_id)) {
                return std::unexpected("skan ROM-ów: zapis gry");
            }
            const auto tags = static_cast<std::int64_t>(detect_variant_tags(name));
            const auto discs = static_cast<std::int64_t>(g.multidisc ? g.files.size() : 1);
            const auto bytes = static_cast<std::int64_t>(size);
            if (vid) {
                if (!exec(
                        db,
                        "UPDATE rom_variants SET game_id=?1, name=?2, base_title=?3, tags=?4, trans_lang=?5, "
                        "discs=?6, size=?7, root_id=?8, seen_at=?9, group_source='title' WHERE id=?10",
                        game_id, name, base, tags, trans, discs, bytes, root_id, now_ms, *vid)) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
            } else {
                if (!exec(db,
                          "INSERT INTO rom_variants(game_id, system_id, name, base_title, tags, trans_lang, "
                          "discs, "
                          "size, root_id, scan_key, seen_at, group_source) "
                          "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 'title')",
                          game_id, sys.system_id, name, base, tags, trans, discs, bytes, root_id, key,
                          now_ms)) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
                vid = db.last_insert_rowid();
            }
            if (!exec(db, "DELETE FROM rom_files WHERE variant_id = ?1", *vid)) {
                return std::unexpected("skan ROM-ów: pliki wersji");
            }
            const std::size_t cut = sys.rel.size() + 1;
            for (const std::string& rel : g.files) {
                if (const auto it = object_of.find(rel);
                    it != object_of.end() &&
                    !exec(
                        db,
                        "INSERT OR IGNORE INTO rom_files(variant_id, pkg_path, object_id) VALUES(?1, ?2, ?3)",
                        *vid, rel.substr(cut), it->second)) {
                    return std::unexpected("skan ROM-ów: pliki wersji");
                }
            }
            ++stats.variants;
        }
    }

    // Zniknięte: ścieżki, wersje (z wyborami kont) i gry bez wersji; obiekty bez ścieżek → `missing`.
    // Pliki na dysku nie są nigdy zmieniane (serwer nie zapisuje w korzeniu ROM-ów).
    if (!exec(db,
              "DELETE FROM user_variant_choice WHERE variant_id IN "
              "(SELECT id FROM rom_variants WHERE root_id = ?1 AND seen_at < ?2)",
              root_id, now_ms) ||
        !exec(db,
              "DELETE FROM variant_overrides WHERE variant_id IN "
              "(SELECT id FROM rom_variants WHERE root_id = ?1 AND seen_at < ?2)",
              root_id, now_ms) ||
        !exec(db,
              "DELETE FROM rom_identity WHERE variant_id IN "
              "(SELECT id FROM rom_variants WHERE root_id = ?1 AND seen_at < ?2)",
              root_id, now_ms) ||
        !exec(db, "DELETE FROM rom_variants WHERE root_id = ?1 AND seen_at < ?2", root_id, now_ms) ||
        !exec(db,
              "UPDATE games SET deleted = 1, updated_at = ?1 WHERE source = 'emu' AND deleted = 0 AND NOT "
              "EXISTS "
              "(SELECT 1 FROM rom_variants v WHERE v.game_id = games.id)",
              now_ms) ||
        !exec(db, "DELETE FROM root_file_paths WHERE root_id = ?1 AND seen_at < ?2", root_id, now_ms) ||
        !db.execute("UPDATE file_objects SET state = 'missing' WHERE state <> 'missing' AND NOT EXISTS "
                    "(SELECT 1 FROM root_file_paths r WHERE r.object_id = file_objects.id)")) {
        return std::unexpected("skan ROM-ów: sprzątanie zniknętych");
    }
    if (!exec(db, "UPDATE library_roots SET last_scan_at = ?1, unknown_json = ?2 WHERE id = ?3", now_ms,
              json_strings(stats.unknown), root_id)) {
        return std::unexpected("skan ROM-ów: zapis korzenia");
    }
    if (!tx->commit()) {
        return std::unexpected("skan ROM-ów: commit");
    }
    return stats;
}

std::expected<HashBatch, std::string> hash_root_batch(db::Database& db, std::int64_t root_id,
                                                      std::int64_t budget_ms, std::int64_t now_ms,
                                                      const Unlock& unlocked) {
    const auto run_unlocked = [&](const std::function<void()>& fn) {
        if (unlocked) {
            unlocked(fn);
        } else {
            fn();
        }
    };
    HashBatch out;
    const auto started = std::chrono::steady_clock::now();
    auto pick = db.prepare(
        "SELECT o.id, o.size, o.mtime_ns, r.path, p.rel_path FROM file_objects o "
        "JOIN root_file_paths p ON p.object_id = o.id JOIN library_roots r ON r.id = p.root_id "
        "WHERE p.root_id = ?1 AND o.state = 'changed' ORDER BY o.id LIMIT 1");
    auto done = db.prepare(
        "UPDATE file_objects SET sha256=?1, crc32=?2, sha1=?3, state='ok', indexed_at=?4 "
        "WHERE id=?5 AND size=?6 AND mtime_ns=?7 AND state='changed'");
    if (!pick || !done) {
        return std::unexpected("sumy ROM-ów: prepare");
    }
    for (;;) {
        if (!pick->reset() || !pick->bind_int(1, root_id)) {
            return std::unexpected("sumy ROM-ów: wybór");
        }
        const auto row = pick->step();
        if (!row) {
            return std::unexpected("sumy ROM-ów: wybór");
        }
        if (!*row) {
            out.finished = true;
            break;
        }
        const std::int64_t id = pick->column_int(0);
        const std::int64_t size = pick->column_int(1);
        const std::int64_t mtime = pick->column_int(2);
        const fs::path path = common::path_of(pick->column_text(3)) / common::path_of(pick->column_text(4));
        if (!pick->reset()) {
            return std::unexpected("sumy ROM-ów: wybór");
        }
        std::expected<RomFileHashes, std::string> h = std::unexpected(std::string());
        std::optional<NtfsFileMeta> after;
        run_unlocked([&] {
            h = hash_file_once(path);
            if (auto m = inspect_ntfs_file(path)) {
                after = *m;
            }
        });
        if (!h || !after || static_cast<std::int64_t>(after->size) != size || after->mtime_ns != mtime) {
            // Plik zniknął albo zmienił się w trakcie: sprawdzi go następny skan (kolejka idzie dalej).
            if (!exec(db, "UPDATE file_objects SET state = 'missing', indexed_at = ?1 WHERE id = ?2", now_ms,
                      id)) {
                return std::unexpected("sumy ROM-ów: zapis");
            }
        } else if (!done->reset() || !done->bind_blob(1, std::as_bytes(std::span(h->sha256))) ||
                   !done->bind_int(2, static_cast<std::int64_t>(h->crc32)) ||
                   !done->bind_blob(3, std::as_bytes(std::span(h->sha1))) || !done->bind_int(4, now_ms) ||
                   !done->bind_int(5, id) || !done->bind_int(6, size) || !done->bind_int(7, mtime) ||
                   !done->step()) {
            return std::unexpected("sumy ROM-ów: zapis");
        }
        ++out.objects;
        if (std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(budget_ms)) {
            break;
        }
    }
    auto totals = db.prepare(
        "SELECT COALESCE(SUM(o.size), 0), COALESCE(SUM(CASE WHEN o.state = 'changed' THEN 0 ELSE o.size "
        "END), 0) "
        "FROM file_objects o WHERE o.id IN (SELECT object_id FROM root_file_paths WHERE root_id = ?1)");
    if (!totals || !totals->bind_int(1, root_id)) {
        return std::unexpected("sumy ROM-ów: postęp");
    }
    const auto t = totals->step();
    if (!t || !*t) {
        return std::unexpected("sumy ROM-ów: postęp");
    }
    out.bytes_total = static_cast<std::uint64_t>(totals->column_int(0));
    out.bytes_done = static_cast<std::uint64_t>(totals->column_int(1));
    return out;
}

std::expected<std::vector<RootSystemCount>, std::string> root_systems(db::Database& db,
                                                                      std::int64_t root_id) {
    auto st = db.prepare(
        "SELECT v.system_id, COUNT(DISTINCT v.game_id) FROM rom_variants v WHERE v.root_id = ?1 "
        "GROUP BY v.system_id ORDER BY v.system_id");
    if (!st || !st->bind_int(1, root_id)) {
        return std::unexpected("systemy korzenia: prepare");
    }
    std::vector<RootSystemCount> out;
    for (;;) {
        const auto row = st->step();
        if (!row) {
            return std::unexpected("systemy korzenia: odczyt");
        }
        if (!*row) {
            return out;
        }
        out.push_back({st->column_text(0), static_cast<std::uint64_t>(st->column_int(1))});
    }
}
}  // namespace es::srv::emu
