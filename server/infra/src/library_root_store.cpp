#include "es/srv/infra/library_root_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "store_util.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <cwctype>
#include <memory>

namespace es::srv::infra {

DbResult<std::vector<api::LibraryRoot>> LibraryRootStore::list() {
    auto s = db_->prepare(
        "SELECT r.id, r.kind, r.path, r.label, r.system_hint, r.io_threads, r.scan_interval_h, NULL, "
        "r.last_scan_at, (SELECT count(*) FROM root_file_paths p WHERE p.root_id = r.id), "
        "(SELECT count(DISTINCT COALESCE(g.main_id, g.id)) FROM rom_variants v JOIN games g ON g.id = "
        "v.game_id "
        "WHERE v.root_id = r.id), "
        "(SELECT group_concat(s, ',') FROM (SELECT DISTINCT v.system_id AS s FROM rom_variants v "
        "WHERE v.root_id = r.id ORDER BY 1)), r.unknown_json, "
        "(SELECT count(*) FROM file_objects o WHERE o.state = 'missing' AND NOT EXISTS "
        "(SELECT 1 FROM root_file_paths p WHERE p.object_id = o.id) AND EXISTS (SELECT 1 FROM rom_files f "
        "JOIN rom_variants v ON v.id = f.variant_id WHERE f.object_id = o.id AND v.root_id = r.id)) "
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
        r.last_scan_at = detail::opt_int(*s, 8);
        r.files = static_cast<int>(s->column_int(9));
        r.games = static_cast<int>(s->column_int(10));
        r.files_missing = static_cast<int>(s->column_int(13));
        if (!s->column_is_null(11)) {
            const std::string list = s->column_text(11);
            for (std::size_t from = 0; from < list.size();) {
                const auto comma = list.find(',', from);
                r.systems.push_back(
                    list.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
                from = comma == std::string::npos ? list.size() : comma + 1;
            }
        }
        if (!s->column_is_null(12)) {
            boost::system::error_code ec;
            const auto v = boost::json::parse(s->column_text(12), ec);
            if (!ec && v.is_array()) {
                for (const auto& e : v.as_array()) {
                    if (e.is_string() && r.unknown.size() < api::kMaxRootSystems) {
                        r.unknown.emplace_back(e.get_string());
                    }
                }
            }
        }
        out.push_back(std::move(r));
    }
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
        "SELECT EXISTS(SELECT 1 FROM root_file_paths p WHERE p.root_id = r.id) OR "
        "EXISTS(SELECT 1 FROM rom_variants v WHERE v.root_id = r.id) "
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
