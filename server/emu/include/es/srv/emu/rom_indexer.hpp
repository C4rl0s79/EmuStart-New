#pragma once
// Indekser ROM-ów na miejscu po NTFS FileIdInfo (Etap 6b-3, ADR 0005/0016/0021).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"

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

// Otwiera plik z `FILE_FLAG_OPEN_REPARSE_POINT` (T-57) i zwraca 128-bitowy FileId, rozmiar i mtime.
[[nodiscard]] std::expected<NtfsFileMeta, std::string> inspect_ntfs_file(const std::filesystem::path& path);

// Jeden odczyt pliku: liczy CRC32, SHA-1, SHA-256 całości oraz SHA-256 chunków 1 MiB.
[[nodiscard]] std::expected<RomFileHashes, std::string> hash_file_once(const std::filesystem::path& path);

struct RootSystemCount {
    std::string system_id;
    std::uint64_t games = 0;
};

struct ScanStats {
    std::uint64_t paths_seen = 0;
    std::uint64_t objects_new = 0;      // nowe pliki (bez sum, policzy je `hash_root_batch`)
    std::uint64_t objects_changed = 0;  // zmieniony rozmiar albo data: sumy do policzenia od nowa
    std::uint64_t objects_reused = 0;   // bez zmian albo drugi link tego samego pliku (hardlink)
    std::uint64_t skipped_reparse = 0;
    std::uint64_t variants = 0;
    std::vector<std::string> unknown;  // foldery bez rozpoznanego systemu
};

struct HashBatch {
    std::uint64_t objects = 0;
    std::uint64_t bytes_done = 0;   // bajty plików korzenia z policzonymi sumami
    std::uint64_t bytes_total = 0;  // bajty wszystkich plików korzenia
    bool finished = false;          // nic więcej do policzenia
};

// Szybki skan korzenia ROM-ów (6b-4, jak EmustartNXT `scanner.py`): tylko listing katalogów (nazwa, rozmiar,
// data, 128-bitowy FileId), bez czytania plików poza arkuszami `.m3u`/`.cue`/`.gdi`. Zapisuje `file_objects`
// (hardlinki = jeden obiekt), `root_file_paths`, gry `emu` z wersjami (`rom_variants`, `rom_files`) i foldery
// nierozpoznane. Sumy kontrolne nowych i zmienionych plików liczy potem `hash_root_batch`.
// `unlocked`: bramka zwalniająca blokadę bazy na czas listingu katalogów.
[[nodiscard]] std::expected<ScanStats, std::string> scan_rom_root(
    db::Database& db, std::int64_t root_id, const std::filesystem::path& root_path,
    const SystemsCatalog& systems, std::int64_t now_ms,
    const std::function<void(std::uint64_t seen)>& on_progress = {},
    const std::function<void(const std::function<void()>&)>& unlocked = {});

// Jedna paczka sum kontrolnych plików korzenia: pliki bez sum, aż minie `budget_ms` (co najmniej jeden plik).
// Czytanie plików poza blokadą bazy (`unlocked`).
[[nodiscard]] std::expected<HashBatch, std::string> hash_root_batch(
    db::Database& db, std::int64_t root_id, std::int64_t budget_ms, std::int64_t now_ms,
    const std::function<void(const std::function<void()>&)>& unlocked = {});

// Gry i systemy korzenia (panel): liczba gier na system, w kolejności id systemu.
[[nodiscard]] std::expected<std::vector<RootSystemCount>, std::string> root_systems(db::Database& db,
                                                                                    std::int64_t root_id);

}  // namespace es::srv::emu
