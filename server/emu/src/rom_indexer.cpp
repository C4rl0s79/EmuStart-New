#include "es/srv/emu/rom_indexer.hpp"

#include "es/common/path.hpp"

#include <windows.h>
// po windows.h
#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <optional>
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

std::expected<IndexStats, std::string> index_rom_root(
    db::Database& db, std::int64_t root_id, const fs::path& root_path, std::int64_t now_ms,
    const std::function<void(std::uint64_t seen, std::uint64_t hashed)>& on_progress,
    const std::function<void(const std::function<void()>&)>& unlocked) {
    struct Candidate {
        fs::path path;
        std::string rel;
        NtfsFileMeta meta;
    };

    const auto run_unlocked = [&](const std::function<void()>& fn) {
        if (unlocked) {
            unlocked(fn);
        } else {
            fn();
        }
    };

    IndexStats stats;
    std::vector<Candidate> candidates;
    run_unlocked([&] {
        std::error_code ec;
        const auto opts = fs::directory_options::skip_permission_denied;
        for (fs::recursive_directory_iterator it(root_path, opts, ec), end; !ec && it != end;
             it.increment(ec)) {
            const fs::path p = it->path();
            if (it->is_symlink(ec)) {
                ++stats.skipped_reparse;
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_directory(ec)) {
                continue;
            }
            const auto meta = inspect_ntfs_file(p);
            if (!meta) {
                continue;
            }
            if (meta->is_reparse) {
                ++stats.skipped_reparse;
                continue;
            }
            ++stats.paths_seen;
            std::string rel = common::utf8_of(p.lexically_relative(root_path));
            std::ranges::replace(rel, '\\', '/');
            candidates.push_back(Candidate{p, std::move(rel), *meta});
        }
    });

    auto find_obj =
        db.prepare("SELECT id, size, mtime_ns FROM file_objects WHERE vol_serial = ?1 AND file_id = ?2");
    auto insert_obj = db.prepare(
        "INSERT INTO file_objects(vol_serial, file_id, size, mtime_ns, links, sha256, crc32, sha1, "
        "state, indexed_at) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, 'ok', ?9)");
    auto update_obj = db.prepare(
        "UPDATE file_objects SET size=?1, mtime_ns=?2, links=?3, sha256=?4, crc32=?5, sha1=?6, "
        "state='ok', indexed_at=?7 WHERE id=?8");
    auto upsert_path = db.prepare(
        "INSERT INTO root_file_paths(root_id, rel_path, object_id, seen_at) VALUES(?1, ?2, ?3, ?4) "
        "ON CONFLICT(root_id, rel_path) DO UPDATE SET object_id=excluded.object_id, "
        "seen_at=excluded.seen_at");
    if (!find_obj || !insert_obj || !update_obj || !upsert_path) {
        return std::unexpected("index_rom_root: prepare failed");
    }

    constexpr std::size_t kBatchSize = 128;
    for (std::size_t base = 0; base < candidates.size(); base += kBatchSize) {
        const std::size_t end = std::min(candidates.size(), base + kBatchSize);
        struct PendingItem {
            std::size_t idx = 0;
            bool existing = false;
            std::int64_t obj_id = 0;
            bool need_hash = false;
            std::optional<std::size_t> duplicate_of;
            std::expected<RomFileHashes, std::string> hashes = std::unexpected(std::string("uninitialized"));
        };
        std::vector<PendingItem> batch;
        batch.reserve(end - base);
        for (std::size_t i = base; i < end; ++i) {
            const Candidate& cand = candidates[i];
            // Within a batch, database writes have not happened yet. Reuse the first
            // occurrence of a physical file even when none of its paths is indexed.
            const auto prior = std::ranges::find_if(batch, [&](const PendingItem& other) {
                const auto& meta = candidates[other.idx].meta;
                return meta.vol_serial == cand.meta.vol_serial && meta.file_id == cand.meta.file_id;
            });
            if (prior != batch.end()) {
                PendingItem item;
                item.idx = i;
                item.duplicate_of = static_cast<std::size_t>(prior - batch.begin());
                batch.push_back(std::move(item));
                ++stats.objects_reused;
                continue;
            }
            if (!find_obj->reset() ||
                !find_obj->bind_int(1, static_cast<std::int64_t>(cand.meta.vol_serial)) ||
                !find_obj->bind_blob(2, cand.meta.file_id)) {
                return std::unexpected("index_rom_root: bind find_obj");
            }
            const auto row = find_obj->step();
            if (!row) {
                return std::unexpected("index_rom_root: step find_obj");
            }
            PendingItem item;
            item.idx = i;
            item.existing = *row;
            if (*row && find_obj->column_int(1) == static_cast<std::int64_t>(cand.meta.size) &&
                find_obj->column_int(2) == cand.meta.mtime_ns) {
                item.obj_id = find_obj->column_int(0);
                ++stats.objects_reused;
            } else {
                if (*row) {
                    item.obj_id = find_obj->column_int(0);
                }
                item.need_hash = true;
            }
            batch.push_back(std::move(item));
        }

        // Release the last SELECT cursor before unlocking the shared connection.
        if (!find_obj->reset()) {
            return std::unexpected("index_rom_root: reset find_obj failed");
        }
        // Hashowanie poza blokadą bazy (`db_mutex`), żeby nie wstrzymywać HTTP ani IPC.
        run_unlocked([&] {
            for (PendingItem& item : batch) {
                if (item.need_hash) {
                    item.hashes = hash_file_once(candidates[item.idx].path);
                }
            }
        });

        auto tx = db.begin();
        if (!tx) {
            return std::unexpected("index_rom_root: begin failed");
        }
        for (PendingItem& item : batch) {
            const Candidate& cand = candidates[item.idx];
            std::int64_t obj_id = item.duplicate_of ? batch[*item.duplicate_of].obj_id : item.obj_id;
            if (item.need_hash) {
                if (!item.hashes) {
                    return std::unexpected(item.hashes.error());
                }
                ++stats.objects_hashed;
                const RomFileHashes& h = *item.hashes;
                if (item.existing) {
                    if (!update_obj->reset() ||
                        !update_obj->bind_int(1, static_cast<std::int64_t>(cand.meta.size)) ||
                        !update_obj->bind_int(2, cand.meta.mtime_ns) ||
                        !update_obj->bind_int(3, static_cast<std::int64_t>(cand.meta.links)) ||
                        !update_obj->bind_blob(4, std::as_bytes(std::span(h.sha256))) ||
                        !update_obj->bind_int(5, static_cast<std::int64_t>(h.crc32)) ||
                        !update_obj->bind_blob(6, std::as_bytes(std::span(h.sha1))) ||
                        !update_obj->bind_int(7, now_ms) || !update_obj->bind_int(8, obj_id) ||
                        !update_obj->step()) {
                        return std::unexpected("index_rom_root: update_obj failed");
                    }
                } else {
                    if (!insert_obj->reset() ||
                        !insert_obj->bind_int(1, static_cast<std::int64_t>(cand.meta.vol_serial)) ||
                        !insert_obj->bind_blob(2, cand.meta.file_id) ||
                        !insert_obj->bind_int(3, static_cast<std::int64_t>(cand.meta.size)) ||
                        !insert_obj->bind_int(4, cand.meta.mtime_ns) ||
                        !insert_obj->bind_int(5, static_cast<std::int64_t>(cand.meta.links)) ||
                        !insert_obj->bind_blob(6, std::as_bytes(std::span(h.sha256))) ||
                        !insert_obj->bind_int(7, static_cast<std::int64_t>(h.crc32)) ||
                        !insert_obj->bind_blob(8, std::as_bytes(std::span(h.sha1))) ||
                        !insert_obj->bind_int(9, now_ms) || !insert_obj->step()) {
                        return std::unexpected("index_rom_root: insert_obj failed");
                    }
                    obj_id = db.last_insert_rowid();
                }
            }
            // Later hardlinks in this batch must reference the actual committed object ID.
            item.obj_id = obj_id;
            if (!upsert_path->reset() || !upsert_path->bind_int(1, root_id) ||
                !upsert_path->bind_text(2, cand.rel) || !upsert_path->bind_int(3, obj_id) ||
                !upsert_path->bind_int(4, now_ms) || !upsert_path->step()) {
                return std::unexpected("index_rom_root: upsert_path failed");
            }
        }
        if (!tx->commit()) {
            return std::unexpected("index_rom_root: batch commit failed");
        }
        if (on_progress) {
            on_progress(stats.paths_seen, stats.objects_hashed);
        }
    }

    auto tx = db.begin();
    if (!tx) {
        return std::unexpected("index_rom_root: final begin failed");
    }
    // Usunięcie znikniętych ścieżek z tego korzenia, oznaczenie sierot i zapis czasu skanu (ADR 0021).
    auto del_missing = db.prepare("DELETE FROM root_file_paths WHERE root_id = ?1 AND seen_at < ?2");
    if (!del_missing || !del_missing->bind_int(1, root_id) || !del_missing->bind_int(2, now_ms) ||
        !del_missing->step()) {
        return std::unexpected("index_rom_root: delete missing paths failed");
    }
    if (!db.execute("UPDATE file_objects SET state = 'missing' WHERE state <> 'missing' AND NOT EXISTS "
                    "(SELECT 1 FROM root_file_paths r WHERE r.object_id = file_objects.id)")) {
        return std::unexpected("index_rom_root: mark missing objects failed");
    }
    auto upd_scan = db.prepare("UPDATE library_roots SET last_scan_at = ?1 WHERE id = ?2");
    if (!upd_scan || !upd_scan->bind_int(1, now_ms) || !upd_scan->bind_int(2, root_id) || !upd_scan->step()) {
        return std::unexpected("index_rom_root: update last_scan_at failed");
    }
    if (!tx->commit()) {
        return std::unexpected("index_rom_root: final commit failed");
    }
    return stats;
}

}  // namespace es::srv::emu
