#include "es/srv/infra/gog_adoption.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "atomic_file.hpp"
#include "store_util.hpp"

#include <windows.h>
// clang-format off
#include <tlhelp32.h>
// clang-format on

#include <cstdint>
#include <span>
#include <vector>

namespace es::srv::infra {

namespace {

// Uchwyt katalogu tylko do odczytu atrybutów, bez blokowania innych.
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE v) noexcept : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&&) = delete;
    Handle& operator=(Handle&&) = delete;
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};

std::optional<std::uint64_t> volume_serial(const std::filesystem::path& dir) {
    const Handle d(CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    FILE_ID_INFO info{};
    if (d.h == INVALID_HANDLE_VALUE ||
        GetFileInformationByHandleEx(d.h, FileIdInfo, &info, sizeof info) == 0) {
        return std::nullopt;
    }
    return info.VolumeSerialNumber;
}

std::optional<std::wstring> volume_path(const std::filesystem::path& dir) {
    std::vector<wchar_t> buf(MAX_PATH + 1);
    if (GetVolumePathNameW(dir.c_str(), buf.data(), static_cast<DWORD>(buf.size())) == 0) {
        return std::nullopt;
    }
    return std::wstring(buf.data());
}

}  // namespace

DbResult<std::optional<GogAdoptionRow>> GogAdoptionStore::get() {
    auto s = db_->prepare(
        "SELECT root_id, state, phase, source_path, target_path, started_at, finished_at FROM gog_adoption "
        "WHERE id = 1");
    ES_TRY(s);
    auto row = detail::first_row(s);
    ES_TRY(row);
    if (!*row) {
        return std::nullopt;
    }
    GogAdoptionRow r;
    r.root_id = s->column_int(0);
    r.state = api::parse<api::ServerJobState>(s->column_text(1)).value_or(api::ServerJobState::failed);
    r.phase = s->column_is_null(2) ? std::nullopt : api::parse<api::GogAdoptPhase>(s->column_text(2));
    r.source_path = s->column_is_null(3) ? std::string() : s->column_text(3);
    r.target_path = s->column_is_null(4) ? std::string() : s->column_text(4);
    r.started_at = detail::opt_int(*s, 5);
    r.finished_at = detail::opt_int(*s, 6);
    return r;
}

DbResult<void> GogAdoptionStore::begin(std::int64_t root_id, std::string_view source, std::string_view target,
                                       std::int64_t now) {
    auto s = db_->prepare(
        "INSERT INTO gog_adoption(id, root_id, state, source_path, target_path, started_at) "
        "VALUES(1, ?1, 'queued', ?2, ?3, ?4) "
        "ON CONFLICT(id) DO UPDATE SET state = 'queued', finished_at = NULL");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, root_id));
    ES_TRY(s->bind_text(2, source));
    ES_TRY(s->bind_text(3, target));
    ES_TRY(s->bind_int(4, now));
    return detail::run(s);
}

DbResult<void> GogAdoptionStore::set_phase(api::GogAdoptPhase phase) {
    auto s = db_->prepare("UPDATE gog_adoption SET phase = ?1 WHERE id = 1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(phase)));
    return detail::run(s);
}

DbResult<void> GogAdoptionStore::set_state(api::ServerJobState state,
                                           std::optional<std::int64_t> finished_at) {
    auto s = db_->prepare("UPDATE gog_adoption SET state = ?1, finished_at = ?2 WHERE id = 1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(state)));
    ES_TRY(finished_at ? s->bind_int(2, *finished_at) : s->bind_null(2));
    return detail::run(s);
}

DbResult<void> GogAdoptionStore::mark_moved() {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto root = db_->prepare(
        "UPDATE library_roots SET path = (SELECT target_path FROM gog_adoption WHERE id = 1) "
        "WHERE id = (SELECT root_id FROM gog_adoption WHERE id = 1)");
    ES_TRY(detail::run(root));
    auto phase = db_->prepare("UPDATE gog_adoption SET phase = 'moved' WHERE id = 1");
    ES_TRY(detail::run(phase));
    return tx->commit();
}

DbResult<void> GogAdoptionStore::put_record(std::string_view product_id, std::string_view build_id,
                                            api::ImportRecordState state) {
    auto s = db_->prepare(
        "INSERT INTO adopt_records(product_id, build_id, state) VALUES(?1, ?2, ?3) "
        "ON CONFLICT(product_id) DO UPDATE SET build_id = excluded.build_id, state = excluded.state");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, build_id));
    ES_TRY(s->bind_text(3, api::to_string(state)));
    return detail::run(s);
}

DbResult<api::GogAdoptCounts> GogAdoptionStore::counts() {
    auto s = db_->prepare(
        "SELECT count(*), "
        "(SELECT count(*) FROM adopt_records r JOIN gog_products p ON p.product_id = r.product_id "
        " WHERE r.state <> 'skipped' AND p.current_build_id IS NOT NULL), "
        "coalesce(sum(state = 'incomplete'), 0), coalesce(sum(state = 'skipped'), 0) FROM adopt_records");
    ES_TRY(s);
    auto row = detail::first_row(s);
    ES_TRY(row);
    api::GogAdoptCounts c;
    c.products_total = static_cast<int>(s->column_int(0));
    c.imported = static_cast<int>(s->column_int(1));
    c.incomplete = static_cast<int>(s->column_int(2));
    c.skipped = static_cast<int>(s->column_int(3));
    return c;
}

DbResult<void> GogAdoptionStore::finish(std::int64_t now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto root = db_->prepare(
        "UPDATE library_roots SET adopted_at = ?1 WHERE id = (SELECT root_id FROM gog_adoption WHERE id = "
        "1)");
    ES_TRY(root);
    ES_TRY(root->bind_int(1, now));
    ES_TRY(detail::run(root));
    auto done = db_->prepare(
        "UPDATE gog_adoption SET phase = 'done', state = 'completed', finished_at = ?1 WHERE id = 1");
    ES_TRY(done);
    ES_TRY(done->bind_int(1, now));
    ES_TRY(detail::run(done));
    return tx->commit();
}

std::optional<bool> same_volume(const std::filesystem::path& a, const std::filesystem::path& b) {
    const auto va = volume_path(a);
    const auto vb = volume_path(b);
    const auto sa = volume_serial(a);
    const auto sb = volume_serial(b);
    if (!va || !vb || !sa || !sb) {
        return std::nullopt;
    }
    return *sa == *sb && CompareStringOrdinal(va->c_str(), static_cast<int>(va->size()), vb->c_str(),
                                              static_cast<int>(vb->size()), TRUE) == CSTR_EQUAL;
}

std::expected<void, MoveDirErrc> move_dir(const std::filesystem::path& from,
                                          const std::filesystem::path& to) {
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0) {
        return {};
    }
    switch (GetLastError()) {
        case ERROR_SHARING_VIOLATION:
        case ERROR_ACCESS_DENIED:
        case ERROR_LOCK_VIOLATION:
            return std::unexpected(MoveDirErrc::in_use);
        case ERROR_NOT_SAME_DEVICE:
            return std::unexpected(MoveDirErrc::not_same_volume);
        default:
            return std::unexpected(MoveDirErrc::other);
    }
}

bool write_text_atomic(const std::filesystem::path& file, std::string_view text) {
    const std::span bytes(reinterpret_cast<const std::uint8_t*>(text.data()),  // NOLINT: bajty tekstu
                          text.size());
    return detail::write_file_atomic(file, bytes) == detail::AtomicWrite::ok;
}

bool process_running(std::wstring_view exe_name) {
    const Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snap.h == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL ok = Process32FirstW(snap.h, &e); ok != 0; ok = Process32NextW(snap.h, &e)) {
        const std::wstring_view name(static_cast<const wchar_t*>(e.szExeFile));
        if (CompareStringOrdinal(name.data(), static_cast<int>(name.size()), exe_name.data(),
                                 static_cast<int>(exe_name.size()), TRUE) == CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

std::optional<ExclusiveLock> ExclusiveLock::open(const std::filesystem::path& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    return ExclusiveLock(h);
}

ExclusiveLock& ExclusiveLock::operator=(ExclusiveLock&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

ExclusiveLock::~ExclusiveLock() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

}  // namespace es::srv::infra
