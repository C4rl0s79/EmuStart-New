#pragma once
// Indekser ROM-ów na miejscu po NTFS FileIdInfo (Etap 6b-3, ADR 0005/0016/0021).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace es::srv::emu {

inline constexpr std::size_t kRomChunkBytes = std::size_t{1} << 20U;  // 1 MiB (ADR 0003/0021)

struct NtfsFileMeta {
    std::uint64_t vol_serial = 0;
    std::array<std::byte, 16> file_id{};
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::uint32_t links = 1;
    bool is_reparse = false;
};

struct RomFileHashes {
    std::uint32_t crc32 = 0;
    crypto::Sha1Digest sha1{};
    crypto::Sha256Digest sha256{};
    std::vector<crypto::Sha256Digest> chunks;
};

struct IndexStats {
    std::uint64_t paths_seen = 0;
    std::uint64_t objects_hashed = 0;
    std::uint64_t objects_reused = 0;
    std::uint64_t skipped_reparse = 0;
};

// Otwiera plik z `FILE_FLAG_OPEN_REPARSE_POINT` (T-57) i zwraca 128-bitowy FileId, rozmiar i mtime.
[[nodiscard]] std::expected<NtfsFileMeta, std::string> inspect_ntfs_file(const std::filesystem::path& path);

// Jeden odczyt pliku: liczy CRC32, SHA-1, SHA-256 całości oraz SHA-256 chunków 1 MiB.
[[nodiscard]] std::expected<RomFileHashes, std::string> hash_file_once(const std::filesystem::path& path);

// Przyrostowe indeksowanie katalogu `root_path` do `file_objects` i `root_file_paths` (tylko odczyt dysku).
// `unlocked`: opcjonalna bramka zwalniająca blokadę bazy na czas przechodzenia katalogu i hashowania.
[[nodiscard]] std::expected<IndexStats, std::string> index_rom_root(
    db::Database& db, std::int64_t root_id, const std::filesystem::path& root_path, std::int64_t now_ms,
    const std::function<void(std::uint64_t seen, std::uint64_t hashed)>& on_progress = {},
    const std::function<void(const std::function<void()>&)>& unlocked = {});

}  // namespace es::srv::emu
