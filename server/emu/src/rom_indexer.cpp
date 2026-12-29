#include "es/srv/emu/rom_indexer.hpp"

#include "es/common/path.hpp"
#include "es/srv/emu/arcade_index.hpp"
#include "es/srv/emu/release_groups.hpp"
#include "es/srv/emu/rom_rules.hpp"
#include "es/srv/infra/library_store.hpp"

#include <windows.h>
// po windows.h
#include <algorithm>
#include <array>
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

// Regiony i największy rozmiar wersji każdej gry: tyle z wersji jest na liście klientów.
using GameFacts = std::map<std::int64_t, std::pair<std::int64_t, std::set<std::string>>>;

std::optional<GameFacts> game_facts(db::Database& db) {
    auto st = db.prepare("SELECT game_id, COALESCE(size, 0), COALESCE(regions_json, '') FROM rom_variants");
    if (!st) {
        return std::nullopt;
    }
    GameFacts out;
    for (;;) {
        const auto row = st->step();
        if (!row) {
            return std::nullopt;
        }
        if (!*row) {
            return out;
        }
        auto& [size, regions] = out[st->column_int(0)];
        size = std::max(size, st->column_int(1));
        regions.insert(st->column_text(2));
    }
}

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

// Długość przedrostka `dir/` w ścieżkach względem korzenia; pusty `dir` = sam korzeń.
std::size_t prefix_size(std::string_view dir) {
    return dir.empty() ? 0 : dir.size() + 1;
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
               std::uint64_t& reparse, const std::function<void(std::uint64_t)>& on_progress,
               std::vector<std::string>& unreadable,
               const std::function<bool(const DirNode&)>& descend = {}) {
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
        if (!list_dir(dir, *vol, node.rel, files, sub, reparse)) {
            if (node.rel.empty()) {
                return false;
            }
            unreadable.push_back(node.rel);
        }
        for (DirNode& d : sub) {
            all_dirs.push_back(d);
            if (depth + 1 < kMaxDepth && (!descend || descend(d))) {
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
    std::string title;    // z pliku gry; pusty = z nazwy
    bool unread = false;  // pliku gry nie dało się teraz otworzyć
};

// Tytuł z nagłówka pliku ze sklepu Xbox 360 (UTF-16BE): nazwa gry, a bez niej nazwa pozycji w sklepie.
// `nullopt`: pliku nie da się teraz otworzyć.
std::optional<std::string> x360_title(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string head(0x1711, '\0');
    if (!in.read(head.data(), static_cast<std::streamsize>(head.size()))) {
        return std::string();
    }
    const std::string_view magic = std::string_view(head).substr(0, 4);
    if (magic != "LIVE" && magic != "PIRS" && magic != "CON ") {
        return std::string();
    }
    for (const auto& [at, units] : {std::pair<std::size_t, std::size_t>{0x1691, 64}, {0x411, 128}}) {
        std::u16string text;
        for (std::size_t i = 0; i < units; ++i) {
            const auto c = static_cast<char16_t>((static_cast<unsigned char>(head[at + 2 * i]) << 8U) |
                                                 static_cast<unsigned char>(head[at + 2 * i + 1]));
            if (c == 0) {
                break;
            }
            // Dane z pliku: bez znaków sterujących, zmiany kierunku i zerowej szerokości, połówek par
            // zastępczych i znaków ™ ® ©.
            const bool dropped = (c >= 0x7F && c <= 0x9F) || (c >= 0x200B && c <= 0x200F) ||
                                 (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) ||
                                 c == 0xFEFF || (c >= 0xD800 && c <= 0xDFFF) || c == 0x2122 || c == 0xAE ||
                                 c == 0xA9;
            if (!dropped && (c > 0x20 || (!text.empty() && text.back() != u' '))) {
                text.push_back(c > 0x20 ? c : u' ');
            }
        }
        while (text.ends_with(u' ')) {
            text.pop_back();
        }
        if (!text.empty()) {
            return common::utf8_of(fs::path(text));
        }
    }
    return std::string();
}

// Pliki jednego katalogu systemu → gry (scanner.py `_group_files` i `_folder_games`).
std::vector<FoundGame> games_of(const fs::path& root, const std::string& sys_rel,
                                const std::vector<const Listed*>& files, const std::set<std::string>& exts,
                                const std::string& system_id) {
    const std::size_t cut = prefix_size(sys_rel);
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
            std::string title;
            bool unread = false;
            if (system_id == "xbox360") {
                const auto kind = [&](const std::string& rel) {
                    return x360_file(std::string_view(rel).substr(cut));
                };
                const std::string& game = *std::ranges::min_element(
                    fl, {}, [&](const std::string& rel) { return kind(rel).value_or(X360File::other); });
                const auto best = kind(game);
                if (best == X360File::addon) {
                    continue;  // same dodatki albo aktualizacje
                }
                if (best) {
                    const auto read = x360_title(root / common::path_of(game));
                    unread = !read;
                    title = read.value_or("");
                    if (!title.empty() && best == X360File::demo) {
                        title += " (Demo)";
                    }
                }
            }
            out.push_back({name, std::move(fl), false, {}, std::move(title), unread});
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
                    out.push_back({l, std::move(parts), false, {}, {}, false});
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
        out.push_back({std::move(m.rel), std::move(m.files), m.multidisc, std::move(m.set_name), {}, false});
    }
    return out;
}

// Nazwa zestawu z automatu: plik bez katalogu i rozszerzenia.
std::string set_name_of(const std::string& rel) {
    const std::string file = rel.substr(rel.rfind('/') + 1);
    return file.substr(0, file.rfind('.'));
}

struct SystemDir {
    std::string rel;  // pusty = korzeń jest folderem systemu
    std::string system_id;
    std::string pool;       // kolekcja tłumaczeń: język albo „+dopisek”; pusty = zwykły folder
    std::string pool_name;  // nazwa folderu kolekcji (w kluczu wersji)
};

// Plik zestawu `dep`: obok gry, potem w głównych folderach tego systemu.
std::optional<std::string> dependency_file(const std::unordered_map<std::string, std::string>& lower_rel,
                                           const std::vector<SystemDir>& dirs, const SystemDir& own,
                                           const std::string& beside, const std::string& dep) {
    std::vector<std::string> places{beside.empty() ? own.rel : join_rel(own.rel, beside)};
    for (const SystemDir& d : dirs) {
        if (d.system_id == own.system_id) {
            places.push_back(d.rel);
        }
    }
    for (const std::string& place : places) {
        for (const std::string_view ext : {".zip", ".7z"}) {
            if (const auto it = lower_rel.find(lower(join_rel(place, dep + std::string(ext))));
                it != lower_rel.end()) {
                return it->second;
            }
        }
    }
    return std::nullopt;
}

// Foldery systemów korzenia (scanner.py `collect_systems`): nazwa folderu (ES, No-Intro, Redump, libretro),
// „korzeń + folder” (WHDLoad „Games”), sam korzeń, gdy żaden podfolder nie pasuje, kolekcje tłumaczeń (sam
// korzeń albo jego folder `[T-En] …`).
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
    if (out.empty()) {  // dodany sam folder systemu, np. `…/snes` albo `…/WHDLoad/Games`
        auto es = match_folder(systems, root_name);
        if (!es) {
            es = match_folder(systems, common::utf8_of(root.parent_path().filename()) + " " + root_name);
        }
        if (es) {
            unknown.clear();  // podfoldery to jego zawartość
            return {{"", *es, {}, {}}};
        }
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

// Zapisany stan wersji: to, co skan ustala z nazwy i plików.
struct Stored {
    std::int64_t root = 0;
    std::int64_t game = 0;
    std::string name;
    std::string base;
    std::int64_t tags = 0;
    std::string trans;
    std::int64_t discs = 0;
    std::int64_t size = 0;
    std::string source;
    std::string regions;
    std::string languages;
    bool operator==(const Stored&) const = default;
};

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

// Oznaczenie dostaje gra, której wszystkie wersje je mają: z betą obok zwykłej wersji gra zostaje na liście.
// Dema Amigi to osobny system, w całości z dem.
// shortcut: gra złożona z samych różnych oznaczeń (demo i beta) nie dostaje żadnego, poprawić po zgłoszeniu.
bool update_hide_flags(db::Database& db, infra::LibraryStore& library) {
    using Tag = api::RomVariantTag;
    using Flag = api::GameFlag;
    static constexpr std::array<std::pair<std::uint32_t, Flag>, 7> kGroups{{
        {api::mask_bit(Tag::beta), Flag::beta},
        {api::mask_bit(Tag::demo), Flag::demo},
        {api::mask_bit(Tag::prototype), Flag::prototype},
        {api::mask_bit(Tag::program), Flag::program},
        {api::mask_bit(Tag::pirate) | api::mask_bit(Tag::hack), Flag::pirate},
        {api::mask_bit(Tag::unlicensed), Flag::unlicensed},
        {api::mask_bit(Tag::bad_dump), Flag::bad_dump},
    }};
    auto rows = db.prepare(
        "SELECT g.id, g.flags, COALESCE(v.tags, 0), g.system_id = 'amigawhddemos' FROM games g "
        "JOIN rom_variants v ON v.game_id = g.id WHERE g.source = 'emu' AND g.deleted = 0 ORDER BY g.id");
    if (!rows) {
        return false;
    }
    std::uint32_t all = 0;
    for (const auto& [tags, flag] : kGroups) {
        all |= api::mask_bit(flag);
    }
    struct Game {
        std::int64_t id = 0;
        std::uint32_t had = 0;
        std::uint32_t common = 0;  // oznaczenia obecne w każdej dotychczasowej wersji
    };
    std::vector<Game> games;
    for (;;) {
        const auto row = rows->step();
        if (!row) {
            return false;
        }
        if (!*row) {
            break;
        }
        const auto tags = static_cast<std::uint32_t>(rows->column_int(2));
        std::uint32_t flags = 0;
        for (const auto& [group, flag] : kGroups) {
            const bool demo_system = flag == Flag::demo && rows->column_int(3) != 0;
            if ((tags & group) != 0U && !demo_system) {
                flags |= api::mask_bit(flag);
            }
        }
        const std::int64_t id = rows->column_int(0);
        if (games.empty() || games.back().id != id) {
            games.push_back({id, static_cast<std::uint32_t>(rows->column_int(1)), flags});
        } else {
            games.back().common &= flags;
        }
    }
    for (const Game& g : games) {
        const std::uint32_t now = (g.had & ~all) | g.common;
        if (now != g.had &&
            (!exec(db, "UPDATE games SET flags = ?1 WHERE id = ?2", static_cast<std::int64_t>(now), g.id) ||
             !library.log_game(g.id, false))) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::expected<ScanStats, std::string> scan_rom_root(
    db::Database& db, std::int64_t root_id, const fs::path& root_path, const SystemsCatalog& systems,
    std::int64_t now_ms, const std::function<void(std::uint64_t seen)>& on_progress, const Unlock& unlocked,
    std::string_view only_system, bool forget_missing) {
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
    std::vector<SystemDir> sys_dirs;
    std::vector<std::string> other_dirs;  // foldery pozostałych platform przy skanie jednej
    std::vector<std::string> unreadable;
    std::vector<std::pair<SystemDir, std::vector<FoundGame>>> found;
    bool walked = false;
    run_unlocked([&] {
        if (only_system.empty()) {
            walked = walk_root(root_path, files, dirs, stats.skipped_reparse, on_progress, unreadable);
            if (!walked) {
                return;
            }
            sys_dirs = system_dirs(root_path, dirs, systems, stats.unknown);
        } else {
            // Najpierw same foldery platform (z pulą tłumaczeń poziom niżej), potem wejście tylko do
            // wybranych.
            walked = walk_root(
                root_path, files, dirs, stats.skipped_reparse, {}, unreadable, [&](const DirNode& d) {
                    return d.rel.find('/') == std::string::npos && is_translation_pool(d.name) &&
                           !match_folder(systems, strip_pool_tag(d.name));
                });
            if (!walked) {
                return;
            }
            sys_dirs = system_dirs(root_path, dirs, systems, stats.unknown);
            for (const SystemDir& s : sys_dirs) {
                if (s.system_id != only_system) {
                    other_dirs.push_back(s.rel);
                }
            }
            std::erase_if(sys_dirs, [&](const SystemDir& s) { return s.system_id != only_system; });
            files.clear();
            dirs.clear();
            const auto inside = [&](const std::string& rel) {
                return std::ranges::any_of(sys_dirs, [&](const SystemDir& s) {
                    return s.rel.empty() || rel == s.rel || rel.starts_with(s.rel + "/");
                });
            };
            walked =
                walk_root(root_path, files, dirs, stats.skipped_reparse, on_progress, unreadable,
                          [&](const DirNode& d) {
                              return inside(d.rel) || std::ranges::any_of(sys_dirs, [&](const SystemDir& s) {
                                         return s.rel.starts_with(d.rel + "/");
                                     });
                          });
            if (!walked) {
                return;
            }
            std::erase_if(files, [&](const Listed& f) { return !inside(f.rel); });
        }
        std::unordered_map<std::string, std::vector<const Listed*>> by_dir;
        for (const Listed& f : files) {
            for (const SystemDir& s : sys_dirs) {
                if (s.rel.empty() || f.rel.starts_with(s.rel + "/")) {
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
    // Folder platformy, którego nie dało się odczytać, to nie pusty folder: nic z korzenia nie znika.
    stats.unreadable =
        static_cast<std::uint64_t>(std::ranges::count_if(unreadable, [&](const std::string& rel) {
            const std::string top = rel.substr(0, rel.find('/'));
            return is_translation_pool(top) || std::ranges::any_of(sys_dirs, [&](const SystemDir& s) {
                       return s.rel.empty() || rel == s.rel || rel.starts_with(s.rel + "/");
                   });
        }));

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
    const auto facts = game_facts(db);
    if (!facts) {
        return std::unexpected("skan ROM-ów: dane gier");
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
    // Trzecia kolumna: wersja ma wszystkie pliki w swoim folderze (wersja bez pliku nie zasłania kopii z
    // innego folderu).
    auto variant_by_key = db.prepare(
        "SELECT v.id, v.root_id, NOT EXISTS (SELECT 1 FROM rom_files f WHERE f.variant_id = v.id AND NOT "
        "EXISTS (SELECT 1 FROM root_file_paths p WHERE p.object_id = f.object_id AND p.root_id = "
        "v.root_id)), "
        "v.game_id, v.name, v.base_title, v.tags, v.trans_lang, v.discs, v.size, v.group_source, "
        "v.regions_json, v.languages_json FROM rom_variants v WHERE v.scan_key = ?1");
    auto seen_variant = db.prepare("UPDATE rom_variants SET seen_at = ?1 WHERE id = ?2");
    auto variant_files =
        db.prepare("SELECT pkg_path, object_id FROM rom_files WHERE variant_id = ?1 ORDER BY pkg_path");
    // CROSS JOIN ustala kolejność: najpierw plik. Inaczej SQLite bez statystyk przegląda przy każdej grze
    // całą platformę (8-50).
    auto other_root_object = db.prepare(
        "SELECT 1 FROM rom_files f CROSS JOIN rom_variants v ON v.id = f.variant_id "
        "WHERE f.object_id = ?1 AND v.system_id = ?2 AND v.root_id <> ?3 AND v.root_id < ?3 AND EXISTS "
        "(SELECT 1 FROM root_file_paths p WHERE p.object_id = f.object_id AND p.root_id = v.root_id) "
        "LIMIT 1");
    auto game_by_title = db.prepare(
        "SELECT g.id FROM rom_variants v JOIN games g ON g.id = v.game_id "
        "WHERE v.system_id = ?1 AND v.base_title = ?2 AND g.source = 'emu' LIMIT 1");
    // Gra po kluczu: także usunięta (plik wrócił na dysk), więc wybory kont zostają. `live` = klient ją ma.
    auto game_by_ext = db.prepare(
        "SELECT g.id, g.deleted = 0 AND g.rev > 0, g.title FROM game_ext_ids e JOIN games g ON g.id = "
        "e.game_id "
        "WHERE e.source = 'emu' AND e.ext_id = ?1");
    // Numer usuniętej wersji nie wraca: pakiet `rom:<numer>` u klienta wskazywałby inną grę.
    auto last_variant = db.prepare(
        "SELECT max(COALESCE((SELECT max(id) FROM rom_variants), 0), COALESCE((SELECT "
        "max(CAST(substr(id, 5) AS INTEGER)) FROM packages WHERE kind = 'rom'), 0))");
    if (!last_variant || !last_variant->step()) {
        return std::unexpected("skan ROM-ów: numer wersji");
    }
    std::int64_t next_variant = last_variant->column_int(0) + 1;
    infra::LibraryStore library(db);
    if (!variant_by_key || !seen_variant || !variant_files || !other_root_object || !game_by_title ||
        !game_by_ext) {
        return std::unexpected("skan ROM-ów: prepare gier");
    }
    // Bez gier z wcześniejszego folderu nie ma o co pytać przy każdej grze (8-110).
    auto earlier = db.prepare("SELECT EXISTS (SELECT 1 FROM rom_variants WHERE root_id < ?1)");
    if (!earlier || !earlier->bind_int(1, root_id) || !earlier->step()) {
        return std::unexpected("skan ROM-ów: wcześniejsze foldery");
    }
    const bool earlier_roots = earlier->column_int(0) != 0;
    ArcadeSets arcade_sets;
    std::unordered_map<std::string, std::string> lower_rel;  // zestawy zależne: nazwa bez względu na litery
    if (std::ranges::any_of(sys_dirs,
                            [&](const SystemDir& s) { return systems.family_of(s.system_id) == "arcade"; })) {
        auto sets = load_arcade_sets(db);
        if (!sets) {
            return std::unexpected(sets.error());
        }
        arcade_sets = std::move(*sets);
        for (const Listed& f : files) {
            lower_rel.emplace(lower(f.rel), f.rel);
        }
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
            const std::string set = arcade ? lower(set_name_of(g.rel)) : std::string();
            const auto known_set = arcade_sets.find(set);
            const ArcadeSet* info = arcade && known_set != arcade_sets.end() ? &known_set->second : nullptr;
            if (info != nullptr && info->support) {
                continue;  // BIOS albo urządzenie: dołączany do gier, sam nie jest grą
            }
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
            std::optional<Stored> stored;
            bool earlier_root = false;
            if (*row) {
                earlier_root = !variant_by_key->column_is_null(1) &&
                               variant_by_key->column_int(1) < root_id && variant_by_key->column_int(2) != 0;
                vid = variant_by_key->column_int(0);
                stored = Stored{.root = variant_by_key->column_int(1),
                                .game = variant_by_key->column_int(3),
                                .name = variant_by_key->column_text(4),
                                .base = variant_by_key->column_text(5),
                                .tags = variant_by_key->column_int(6),
                                .trans = variant_by_key->column_text(7),
                                .discs = variant_by_key->column_int(8),
                                .size = variant_by_key->column_int(9),
                                .source = variant_by_key->column_text(10),
                                .regions = variant_by_key->column_text(11),
                                .languages = variant_by_key->column_text(12)};
            }
            if (!variant_by_key->reset()) {
                return std::unexpected("skan ROM-ów: wersja");
            }
            if (earlier_root) {
                continue;  // ta sama ścieżka we wcześniejszym korzeniu wygrywa (NXT `rom_roots`)
            }
            // Podfolder gry, którego nie dało się odczytać: spis plików byłby niepełny.
            const std::string inside = join_rel(sys.rel, g.rel) + "/";
            const bool partial = std::ranges::any_of(
                unreadable, [&](const std::string& rel) { return (rel + "/").starts_with(inside); });
            if (partial && !vid) {
                continue;
            }
            if ((g.unread || partial) && vid) {  // zajęty plik nie zmienia tytułu ani klucza znanej gry
                if (!exec(db, "UPDATE rom_variants SET seen_at = ?1 WHERE id = ?2", now_ms, *vid)) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
                continue;
            }
            const auto first = object_of.find(g.files.front());
            if (first == object_of.end()) {
                continue;
            }
            // Ten sam plik (hardlink) jest już grą tego systemu we wcześniejszym korzeniu: to ta sama gra.
            bool duplicate = false;
            if (earlier_roots) {
                if (!other_root_object->reset() || !other_root_object->bind_int(1, first->second) ||
                    !other_root_object->bind_text(2, sys.system_id) ||
                    !other_root_object->bind_int(3, root_id)) {
                    return std::unexpected("skan ROM-ów: hardlink");
                }
                row = other_root_object->step();
                if (!row) {
                    return std::unexpected("skan ROM-ów: hardlink");
                }
                duplicate = *row;
                if (!other_root_object->reset()) {
                    return std::unexpected("skan ROM-ów: hardlink");
                }
            }
            if (duplicate) {
                continue;
            }
            std::string name = g.multidisc && !g.set_name.empty() ? g.set_name : name_of(g.rel);
            if (!g.title.empty()) {
                name = g.title;
            } else if (const std::string e = ext_of(name);
                       !e.empty() && e.size() <= 4 && name.size() > e.size() + 1) {
                name.resize(name.size() - e.size() - 1);
            }
            if (is_bios_name(name)) {
                continue;  // wpis z wcześniejszego skanu znika niżej, razem z wersjami bez pliku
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
            std::string base = arcade ? lower(name) : base_title(name);
            if (base.empty()) {
                base = lower(name);  // sama treść w nawiasach
            }
            if (info != nullptr) {
                // Klon to wersja gry rodzica; bez rodzica w indeksie zostaje osobną grą.
                const auto parent = arcade_sets.find(info->parent);
                base = parent != arcade_sets.end() ? parent->first : set;
                title = split_title(parent != arcade_sets.end() ? parent->second.title : info->title).first;
                name = info->title + " · " + set;
            }
            std::string trans = sys.pool;
            if (trans.empty() && is_translation(name)) {
                trans = translation_lang(name);
                if (trans.empty()) {
                    trans = "?";
                }
            }
            // Pliki wersji: (ścieżka na serwerze, ścieżka w pakiecie). Zestaw z automatu dostaje obok siebie
            // rodzica i BIOS, z których bierze brakujące pliki (NXT `_arcade_deps`).
            // shortcut: tylko z tego samego korzenia, inne korzenie gdy ktoś trzyma BIOS osobno.
            const std::size_t cut = prefix_size(sys.rel);
            std::vector<std::pair<std::string, std::string>> parts;
            parts.reserve(g.files.size());
            for (const std::string& rel : g.files) {
                parts.emplace_back(rel, rel.substr(cut));
            }
            for (const std::string& dep :
                 info != nullptr ? arcade_dependencies(arcade_sets, set) : std::vector<std::string>{}) {
                const std::string beside = parent_of(g.rel);
                if (const auto hit = dependency_file(lower_rel, sys_dirs, sys, beside, dep)) {
                    parts.emplace_back(*hit, join_rel(beside, hit->substr(hit->rfind('/') + 1)));
                }
            }
            std::uint64_t size = 0;
            for (const auto& [rel, in_package] : parts) {
                if (const auto it = size_of.find(rel); it != size_of.end()) {
                    size += it->second;
                }
            }
            const std::string ext_id = rom_game_ext_id(sys.system_id, base);
            if (!game_by_ext->reset() || !game_by_ext->bind_text(1, ext_id)) {
                return std::unexpected("skan ROM-ów: klucz gry");
            }
            row = game_by_ext->step();
            if (!row) {
                return std::unexpected("skan ROM-ów: klucz gry");
            }
            const bool keyed = *row;
            std::int64_t game_id = keyed ? game_by_ext->column_int(0) : 0;
            const bool live = keyed && game_by_ext->column_int(1) != 0;
            const bool renamed = info != nullptr && (!keyed || game_by_ext->column_text(2) != title);
            if (!game_by_ext->reset()) {
                return std::unexpected("skan ROM-ów: klucz gry");
            }
            if (!keyed) {  // gra ze skanu sprzed 6b-10a: ma wersje, nie ma klucza
                if (!game_by_title->reset() || !game_by_title->bind_text(1, sys.system_id) ||
                    !game_by_title->bind_text(2, base)) {
                    return std::unexpected("skan ROM-ów: gra");
                }
                row = game_by_title->step();
                if (!row) {
                    return std::unexpected("skan ROM-ów: gra");
                }
                game_id = *row ? game_by_title->column_int(0) : 0;
                if (!game_by_title->reset()) {
                    return std::unexpected("skan ROM-ów: gra");
                }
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
            } else if (!live && !exec(db, "UPDATE games SET deleted = 0, updated_at = ?1 WHERE id = ?2",
                                      now_ms, game_id)) {
                return std::unexpected("skan ROM-ów: zapis gry");
            }
            if (renamed && !exec(db, "UPDATE games SET title = ?1, sort_title = ?2 WHERE id = ?3", title,
                                 lower(title), game_id)) {
                return std::unexpected("skan ROM-ów: tytuł gry");
            }
            if (!keyed && !exec(db, "INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(?1, 'emu', ?2)",
                                game_id, ext_id)) {
                return std::unexpected("skan ROM-ów: klucz gry");
            }
            if ((!live || renamed) && !library.log_game(game_id, false)) {
                return std::unexpected("skan ROM-ów: dziennik zmian");
            }
            const NameLocales locales = name_locales(name);
            const std::string regions = json_strings(locales.regions);
            const std::string languages = json_strings(locales.languages);
            const auto tags = static_cast<std::int64_t>(
                detect_variant_tags(name) |
                (info != nullptr && base != set ? api::mask_bit(api::RomVariantTag::alternate) : 0U));
            const auto discs = static_cast<std::int64_t>(g.multidisc ? g.files.size() : 1);
            const auto bytes = static_cast<std::int64_t>(size);
            const Stored now{.root = root_id,
                             .game = game_id,
                             .name = name,
                             .base = base,
                             .tags = tags,
                             .trans = trans,
                             .discs = discs,
                             .size = bytes,
                             .source = "title",
                             .regions = regions,
                             .languages = languages};
            if (vid && stored == now) {  // bez zmian: sam znacznik skanu, większość gier przy każdym kolejnym
                if (!seen_variant->reset() || !seen_variant->bind_int(1, now_ms) ||
                    !seen_variant->bind_int(2, *vid) || !seen_variant->step()) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
            } else if (vid) {
                if (!exec(
                        db,
                        "UPDATE rom_variants SET game_id=?1, name=?2, base_title=?3, tags=?4, trans_lang=?5, "
                        "discs=?6, size=?7, root_id=?8, seen_at=?9, group_source='title', regions_json=?10, "
                        "languages_json=?11 WHERE id=?12",
                        game_id, name, base, tags, trans, discs, bytes, root_id, now_ms, regions, languages,
                        *vid)) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
            } else {
                if (!exec(db,
                          "INSERT INTO rom_variants(game_id, system_id, name, base_title, tags, trans_lang, "
                          "discs, "
                          "size, root_id, scan_key, seen_at, group_source, regions_json, languages_json, id) "
                          "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 'title', ?12, ?13, ?14)",
                          game_id, sys.system_id, name, base, tags, trans, discs, bytes, root_id, key, now_ms,
                          regions, languages, next_variant)) {
                    return std::unexpected("skan ROM-ów: zapis wersji");
                }
                vid = next_variant++;
            }
            std::map<std::string, std::int64_t> wanted;  // pierwszy plik o danej ścieżce, jak przy zapisie
            for (const auto& [rel, in_package] : parts) {
                if (const auto it = object_of.find(rel); it != object_of.end()) {
                    wanted.emplace(in_package, it->second);
                }
            }
            std::map<std::string, std::int64_t> had;
            if (!variant_files->reset() || !variant_files->bind_int(1, *vid)) {
                return std::unexpected("skan ROM-ów: pliki wersji");
            }
            for (;;) {
                const auto file = variant_files->step();
                if (!file) {
                    return std::unexpected("skan ROM-ów: pliki wersji");
                }
                if (!*file) {
                    break;
                }
                had.emplace(variant_files->column_text(0), variant_files->column_int(1));
            }
            if (!variant_files->reset()) {
                return std::unexpected("skan ROM-ów: pliki wersji");
            }
            if (had == wanted) {
                ++stats.variants;
                continue;
            }
            if (!exec(db, "DELETE FROM rom_files WHERE variant_id = ?1", *vid)) {
                return std::unexpected("skan ROM-ów: pliki wersji");
            }
            for (const auto& [in_package, object] : wanted) {
                if (!exec(db, "INSERT INTO rom_files(variant_id, pkg_path, object_id) VALUES(?1, ?2, ?3)",
                          *vid, in_package, object)) {
                    return std::unexpected("skan ROM-ów: pliki wersji");
                }
            }
            ++stats.variants;
        }
    }

    const std::string only(only_system);  // pusty tekst, nie NULL: warunek `?3 IN ('', …)`
    // Skan jednej platformy zapomina też stare ścieżki jej plików po przeniesieniu folderu, ale nie te w
    // folderach innych platform (MAME i FBNeo mają wspólne pliki).
    const auto forget_paths = [&]() -> bool {
        if (only.empty()) {
            return exec(db, "DELETE FROM root_file_paths WHERE root_id = ?1 AND seen_at < ?2", root_id,
                        now_ms);
        }
        const auto under = [](std::string_view rel, const std::string& dir) {
            return dir.empty() || rel.starts_with(dir + "/");
        };
        auto st = db.prepare(
            "SELECT p.rel_path, EXISTS (SELECT 1 FROM rom_files f CROSS JOIN rom_variants v ON v.id = "
            "f.variant_id "
            "WHERE f.object_id = p.object_id AND v.system_id = ?3) FROM root_file_paths p "
            "WHERE p.root_id = ?1 AND p.seen_at < ?2");
        if (!st || !st->bind_int(1, root_id) || !st->bind_int(2, now_ms) || !st->bind_text(3, only)) {
            return false;
        }
        std::vector<std::string> old;
        for (;;) {
            const auto row = st->step();
            if (!row) {
                return false;
            }
            if (!*row) {
                break;
            }
            std::string rel = st->column_text(0);
            if (std::ranges::any_of(sys_dirs, [&](const SystemDir& s) { return under(rel, s.rel); }) ||
                (st->column_int(1) != 0 &&
                 std::ranges::none_of(other_dirs, [&](const std::string& d) { return under(rel, d); }))) {
                old.push_back(std::move(rel));
            }
        }
        return std::ranges::all_of(old, [&](const std::string& rel) {
            return exec(db, "DELETE FROM root_file_paths WHERE root_id = ?1 AND rel_path = ?2", root_id, rel);
        });
    };
    // Skan niczego nie usuwa z powodu braku pliku (8-98): odłączony dysk to nie decyzja o usunięciu gier.
    // Wersja znika tylko, gdy jej pliki są w tym folderze pod inną nazwą albo przestały być grą (plik
    // wspólny z inną platformą, jak w MAME i FBNeo, to za mało), i na wyraźne polecenie administratora
    // (`forget_missing`). Pliki na dysku nie są nigdy zmieniane.
    if (stats.unreadable == 0 &&
        (!forget_paths() ||
         !db.execute("UPDATE file_objects SET state = 'missing' WHERE state <> 'missing' AND NOT EXISTS "
                     "(SELECT 1 FROM root_file_paths r WHERE r.object_id = file_objects.id)") ||
         // Ten sam plik (numer, rozmiar, data) wrócił: znane sumy dalej obowiązują.
         !db.execute("UPDATE file_objects SET state = CASE WHEN sha256 IS NULL THEN 'changed' ELSE 'ok' END "
                     "WHERE state = 'missing' AND EXISTS "
                     "(SELECT 1 FROM root_file_paths r WHERE r.object_id = file_objects.id)") ||
         !db.execute("CREATE TEMP TABLE IF NOT EXISTS scan_dropped(id INTEGER PRIMARY KEY)") ||
         !db.execute("DELETE FROM scan_dropped") ||
         !exec(db,
               "INSERT INTO scan_dropped SELECT v.id FROM rom_variants v WHERE v.root_id = ?1 AND "
               "v.seen_at < ?2 AND ?3 IN ('', v.system_id) AND (?4 <> 0 OR NOT EXISTS "
               "(SELECT 1 FROM rom_files f WHERE f.variant_id = v.id AND (NOT EXISTS "
               "(SELECT 1 FROM root_file_paths p WHERE p.object_id = f.object_id AND p.root_id = v.root_id) "
               "OR (EXISTS (SELECT 1 FROM rom_files b JOIN rom_variants o ON o.id = b.variant_id "
               "WHERE b.object_id = f.object_id AND o.system_id <> v.system_id) AND NOT EXISTS "
               "(SELECT 1 FROM rom_files b JOIN rom_variants n ON n.id = b.variant_id WHERE b.object_id = "
               "f.object_id AND n.system_id = v.system_id AND n.seen_at = ?2)))))",
               root_id, now_ms, only, static_cast<std::int64_t>(forget_missing ? 1 : 0)) ||
         // Ten sam plik pod nową nazwą: wybór gracza idzie za plikiem.
         !exec(db,
               "UPDATE user_variant_choice SET variant_id = COALESCE((SELECT n.id FROM rom_files a "
               "JOIN rom_files b ON b.object_id = a.object_id JOIN rom_variants n ON n.id = b.variant_id "
               "JOIN rom_variants o ON o.id = a.variant_id WHERE a.variant_id = "
               "user_variant_choice.variant_id AND n.game_id = o.game_id AND n.system_id = o.system_id AND "
               "n.seen_at = ?1 ORDER BY n.id LIMIT 1), variant_id) "
               "WHERE variant_id IN (SELECT id FROM scan_dropped)",
               now_ms) ||
         !db.execute("DELETE FROM user_variant_choice WHERE variant_id IN (SELECT id FROM scan_dropped)") ||
         !db.execute("DELETE FROM variant_overrides WHERE variant_id IN (SELECT id FROM scan_dropped)") ||
         !db.execute("DELETE FROM rom_identity WHERE variant_id IN (SELECT id FROM scan_dropped)") ||
         !db.execute("DELETE FROM rom_variants WHERE id IN (SELECT id FROM scan_dropped)"))) {
        return std::unexpected("skan ROM-ów: sprzątanie wersji");
    }
    std::vector<std::int64_t> gone;
    auto orphans = db.prepare(
        "SELECT id FROM games g WHERE source = 'emu' AND deleted = 0 AND NOT EXISTS "
        "(SELECT 1 FROM rom_variants v WHERE v.game_id = g.id)");
    if (!orphans) {
        return std::unexpected("skan ROM-ów: zniknięte gry");
    }
    for (;;) {
        const auto row = orphans->step();
        if (!row) {
            return std::unexpected("skan ROM-ów: zniknięte gry");
        }
        if (!*row) {
            break;
        }
        gone.push_back(orphans->column_int(0));
    }
    for (const std::int64_t id : gone) {
        if (!exec(db, "UPDATE games SET deleted = 1, updated_at = ?1 WHERE id = ?2", now_ms, id) ||
            !library.log_game(id, true)) {
            return std::unexpected("skan ROM-ów: zniknięte gry");
        }
    }
    if (!update_hide_flags(db, library)) {
        return std::unexpected("skan ROM-ów: oznaczenia gier");
    }
    if (!group_releases(db, library, systems)) {
        return std::unexpected("skan ROM-ów: wydania gier");
    }
    const auto now_facts = game_facts(db);
    if (!now_facts) {
        return std::unexpected("skan ROM-ów: dane gier");
    }
    std::set<std::int64_t> touched;
    for (const auto& [id, f] : *facts) {
        if (const auto it = now_facts->find(id); it == now_facts->end() || it->second != f) {
            touched.insert(id);
        }
    }
    for (const auto& [id, f] : *now_facts) {
        if (!facts->contains(id)) {
            touched.insert(id);
        }
    }
    if (!std::ranges::all_of(touched, [&](std::int64_t id) { return library.touch_game(id).has_value(); })) {
        return std::unexpected("skan ROM-ów: dane gier");
    }
    if (only_system.empty() &&
        !exec(db, "UPDATE library_roots SET last_scan_at = ?1, unknown_json = ?2 WHERE id = ?3", now_ms,
              json_strings(stats.unknown), root_id)) {
        return std::unexpected("skan ROM-ów: zapis korzenia");
    }
    if (!tx->commit()) {
        return std::unexpected("skan ROM-ów: commit");
    }
    return stats;
}

std::int64_t known_files(db::Database& db, std::int64_t root_id, std::string_view system_id) {
    auto st = system_id.empty()
                  ? db.prepare("SELECT COUNT(*) FROM root_file_paths WHERE root_id = ?1")
                  : db.prepare(
                        "SELECT COUNT(*) FROM rom_variants v JOIN rom_files f ON f.variant_id = v.id "
                        "WHERE v.root_id = ?1 AND v.system_id = ?2");
    if (!st || !st->bind_int(1, root_id) || (!system_id.empty() && !st->bind_text(2, system_id))) {
        return 0;
    }
    const auto row = st->step();
    return row && *row ? st->column_int(0) : 0;
}

}  // namespace es::srv::emu
