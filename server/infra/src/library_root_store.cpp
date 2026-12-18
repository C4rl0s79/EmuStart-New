#include "es/srv/infra/library_root_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "store_util.hpp"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <memory>

namespace es::srv::infra {

DbResult<std::vector<api::LibraryRoot>> LibraryRootStore::list() {
    auto s = db_->prepare(
        "SELECT r.id, r.kind, r.path, r.label, r.system_hint, r.io_threads, r.scan_interval_h, r.adopted_at, "
        "r.last_scan_at, (SELECT count(*) FROM root_file_paths p WHERE p.root_id = r.id) "
        "FROM library_roots r ORDER BY r.id");
    ES_TRY(s);
    std::vector<api::LibraryRoot> out;
    for (;;) {
        auto row = detail::first_row(s);
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        api::LibraryRoot r;
        r.id = s->column_int(0);
        r.kind = api::parse<api::LibraryRootKind>(s->column_text(1)).value_or(api::LibraryRootKind::roms);
        r.path = s->column_text(2);
        r.label = s->column_is_null(3) ? std::string() : s->column_text(3);
        r.system_hint = s->column_is_null(4) ? std::nullopt : std::optional(s->column_text(4));
        r.io_threads = static_cast<int>(detail::opt_int(*s, 5).value_or(2));
        if (r.kind == api::LibraryRootKind::roms) {
            r.scan_interval_h = static_cast<int>(detail::opt_int(*s, 6).value_or(24));
        }
        r.adopted = r.kind == api::LibraryRootKind::gog && !s->column_is_null(7);
        r.last_scan_at = detail::opt_int(*s, 8);
        r.files = static_cast<int>(s->column_int(9));
        // shortcut: `games` = 0 do indeksowania ROM-ów (wtedy liczba gier z plikami w korzeniu).
        out.push_back(std::move(r));
    }
}

DbResult<std::vector<api::RomSystemSummary>> LibraryRootStore::rom_systems() {
    auto s = db_->prepare(
        "SELECT r.id, r.path, p.rel_path, COALESCE(fo.size, 0) "
        "FROM library_roots r "
        "JOIN root_file_paths p ON p.root_id = r.id "
        "JOIN file_objects fo ON fo.id = p.object_id "
        "WHERE r.kind = 'roms'");
    ES_TRY(s);
    struct Bucket {
        std::string system_id;
        std::string system_name;
        std::int64_t root_id = 0;
        std::string full_dir;
        std::int64_t files = 0;
        std::int64_t bytes = 0;
    };
    std::map<std::pair<std::int64_t, std::string>, Bucket> buckets;
    for (;;) {
        auto row = detail::first_row(s);
        ES_TRY(row);
        if (!*row) {
            break;
        }
        const std::int64_t root_id = s->column_int(0);
        const std::string root_path = s->column_text(1);
        std::string rel = s->column_text(2);
        const std::int64_t fsize = s->column_int(3);
        for (char& ch : rel) {
            if (ch == '\\') {
                ch = '/';
            }
        }
        const std::size_t last_slash = rel.rfind('/');
        const std::string parent_rel =
            last_slash == std::string::npos ? std::string() : rel.substr(0, last_slash);
        const std::size_t prev_slash = parent_rel.rfind('/');
        const std::string leaf =
            parent_rel.empty()
                ? std::string("(główny)")
                : (prev_slash == std::string::npos ? parent_rel : parent_rel.substr(prev_slash + 1));
        std::string key_low = parent_rel;
        for (char& ch : key_low) {
            if (ch >= 'A' && ch <= 'Z') {
                ch = static_cast<char>(ch - 'A' + 'a');
            }
        }
        auto& b = buckets[{root_id, key_low}];
        if (b.root_id == 0) {
            b.root_id = root_id;
            b.system_id = leaf;
            b.system_name = leaf;
            b.full_dir = parent_rel.empty() ? root_path : (root_path + "\\" + parent_rel);
            for (char& ch : b.full_dir) {
                if (ch == '/') {
                    ch = '\\';
                }
            }
        }
        b.files += 1;
        b.bytes += fsize;
    }
    std::vector<api::RomSystemSummary> out;
    out.reserve(buckets.size());
    for (auto& [k, b] : buckets) {
        api::RomSystemSummary x;
        x.system_id = std::move(b.system_id);
        x.system_name = std::move(b.system_name);
        x.root_id = b.root_id;
        x.root_path = std::move(b.full_dir);
        x.file_count = b.files;
        x.variant_count = 0;
        x.total_bytes = b.bytes;
        out.push_back(std::move(x));
    }
    std::ranges::sort(out, [](const api::RomSystemSummary& a, const api::RomSystemSummary& b) {
        return a.system_name < b.system_name;
    });
    return out;
}

DbResult<std::int64_t> LibraryRootStore::insert(const api::LibraryRootCreate& req, std::string_view path,
                                                std::int64_t now) {
    auto s = db_->prepare(
        "INSERT INTO library_roots(kind, path, label, system_hint, io_threads, scan_interval_h, created_at) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(req.kind)));
    ES_TRY(s->bind_text(2, path));
    ES_TRY(s->bind_text(3, req.label));
    ES_TRY(req.system_hint ? s->bind_text(4, *req.system_hint) : s->bind_null(4));
    ES_TRY(s->bind_int(5, req.io_threads));
    ES_TRY(s->bind_int(6, req.scan_interval_h));
    ES_TRY(s->bind_int(7, now));
    ES_TRY(detail::run(s));
    return db_->last_insert_rowid();
}

DbResult<RootRemoval> LibraryRootStore::remove(std::int64_t id) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare(
        "SELECT r.kind = 'gog' AND r.adopted_at IS NOT NULL "
        "OR EXISTS(SELECT 1 FROM root_file_paths p WHERE p.root_id = r.id) "
        "OR EXISTS(SELECT 1 FROM gog_adoption a WHERE a.root_id = r.id) "
        "FROM library_roots r WHERE r.id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = detail::first_row(s);
    ES_TRY(row);
    if (!*row) {
        return RootRemoval::not_found;
    }
    if (s->column_int(0) != 0) {
        return RootRemoval::in_use;
    }
    auto del = db_->prepare("DELETE FROM library_roots WHERE id = ?1");
    ES_TRY(del);
    ES_TRY(del->bind_int(1, id));
    ES_TRY(detail::run(del));
    ES_TRY(tx->commit());
    return RootRemoval::removed;
}

std::expected<std::filesystem::path, RootDirErrc> check_root_dir(const std::filesystem::path& p) {
    const std::wstring w = p.wstring();
    // Tylko `X:\…`: UNC (`\\host\…`) to dysk innego komputera (ADR 0016, T-55).
    if (w.size() < 3 || w[1] != L':' || (w[2] != L'\\' && w[2] != L'/') || !std::iswalpha(w[0])) {
        return std::unexpected(RootDirErrc::not_absolute);
    }
    const std::wstring drive = w.substr(0, 2) + L"\\";
    if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
        return std::unexpected(RootDirErrc::not_local);  // dysk sieciowy (zmapowany udział), wymienny, CD
    }
    const auto close = [](HANDLE h) { CloseHandle(h); };
    const std::unique_ptr<void, decltype(close)> h(
        CreateFileW(w.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr),
        close);
    BY_HANDLE_FILE_INFORMATION info{};
    if (h.get() == INVALID_HANDLE_VALUE || GetFileInformationByHandle(h.get(), &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return std::unexpected(RootDirErrc::not_directory);
    }
    // Sterowniki bez menedżera montowania (np. RAM-dysk) nie obsługują `GetFinalPathNameByHandleW`
    // (ERROR_INVALID_FUNCTION): wtedy pełna ścieżka i długie nazwy z `GetFullPathNameW`/`GetLongPathNameW`.
    const auto win32_path = [](auto&& call) {
        std::wstring buf(MAX_PATH, L'\0');
        for (;;) {
            const DWORD n = call(buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0) {
                return std::wstring();
            }
            if (n < buf.size()) {
                buf.resize(n);
                return buf;
            }
            buf.resize(n);
        }
    };
    std::wstring buf = win32_path([&](wchar_t* out, DWORD size) {
        return GetFinalPathNameByHandleW(h.get(), out, size, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    });
    if (buf.empty()) {
        const std::wstring full = win32_path(
            [&](wchar_t* out, DWORD size) { return GetFullPathNameW(w.c_str(), size, out, nullptr); });
        buf = win32_path([&](wchar_t* out, DWORD size) { return GetLongPathNameW(full.c_str(), out, size); });
    }
    if (buf.empty()) {
        return std::unexpected(RootDirErrc::not_directory);
    }
    if (buf.starts_with(L"\\\\?\\UNC\\")) {
        return std::unexpected(RootDirErrc::not_local);
    }
    if (buf.starts_with(L"\\\\?\\")) {
        buf.erase(0, 4);
    }
    std::filesystem::path canonical(buf);
    std::wstring windir(MAX_PATH, L'\0');
    const UINT wn = GetSystemWindowsDirectoryW(windir.data(), static_cast<UINT>(windir.size()));
    if (wn > 0 && wn < windir.size()) {
        windir.resize(wn);
        if (path_within(canonical, windir) || path_within(windir, canonical)) {
            return std::unexpected(RootDirErrc::system_dir);
        }
    }
    return canonical;
}

bool path_within(const std::filesystem::path& inner, const std::filesystem::path& outer) {
    const std::filesystem::path in = inner.lexically_normal();
    const std::filesystem::path out = outer.lexically_normal();
    auto i = in.begin();
    const auto ie = in.end();
    for (const auto& seg : out) {
        if (seg.empty()) {
            continue;  // końcowy separator
        }
        while (i != ie && i->empty()) {
            ++i;
        }
        if (i == ie || CompareStringOrdinal(seg.c_str(), -1, i->c_str(), -1, TRUE) != CSTR_EQUAL) {
            return false;
        }
        ++i;
    }
    return true;
}

}  // namespace es::srv::infra
