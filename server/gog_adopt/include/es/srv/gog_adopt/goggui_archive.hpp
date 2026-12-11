#pragma once

// Czytnik archiwum depotów GogGui v1 (AUDYT-GOGGUI §3.1, ADR 0016): `<katalog pobierania>/_depots/` z
// `archive.json`, `products/<pid>/<build>.json|.meta.json`, `migrations/<pid>.json`,
// `manifests/depot|dep/ab/cd/<id>.json` (JSON po dekompresji) i `chunks/ab/cd/<md5 skompresowanego>`.
// Tylko odczyt: pliki otwierane bez blokowania zapisu innym, nic nie jest zapisywane (przejęcie: 5b-2).
// Biblioteka do usunięcia po przejęciu (ARCHITECTURE §9).

#include "es/crypto/hash.hpp"
#include "es/srv/gog/gog_cdn.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::gog_adopt {

enum class ArchiveErrc {
    not_archive,         // brak `archive.json`
    unsupported_format,  // obcy format, nowsza wersja, plik spoza formatu
    io_error,
};

struct ArchiveError {
    ArchiveErrc code = ArchiveErrc::io_error;
    std::string message;
};

template <class T>
using ArchiveResult = std::expected<T, ArchiveError>;

struct ManifestRef {
    bool dependency = false;  // `manifests/dep` (redist) zamiast `manifests/depot`
    std::string id;
};

struct BuildRecord {
    std::string product_id;
    std::string build_id;
    bool complete = false;  // `state == "complete"`
    bool has_meta = false;  // `<build>.meta.json` istnieje
    std::vector<ManifestRef> manifests;
};

struct Journal {
    std::string product_id;
    std::string phase;
};

struct ArchiveScan {
    std::vector<BuildRecord> records;
    std::vector<Journal> journals;
    // Pliki rekordów i dzienników pominięte: `pid`/`build` spoza `^[0-9]+$` (T-54), zły JSON, obcy format.
    std::size_t rejected = 0;
};

// Faza GogGui, której sprzątanie nie zostało dokończone (`committed`, `cleanup`, `cleanup_failed`).
[[nodiscard]] bool pending_cleanup(std::string_view phase) noexcept;

enum class ChunkState { ok, missing, corrupt };

class GogGuiArchive {
public:
    // `root` = katalog `_depots`. `archive.json`: `goggui-depot-archive`, wersja 1, albo (przejęcie w toku,
    // `server_id` niepusty) znacznik tego serwera `es-server-gog-store` v1 z tym `server_id`.
    [[nodiscard]] static ArchiveResult<GogGuiArchive> open(std::filesystem::path root,
                                                           std::string_view server_id = {});

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
    [[nodiscard]] ArchiveResult<ArchiveScan> scan() const;
    // Chunki manifestu (pliki i kontener SFC); nullopt = brak pliku manifestu.
    [[nodiscard]] ArchiveResult<std::optional<std::vector<gog::CdnChunk>>> manifest_chunks(
        const ManifestRef& m) const;
    // Identyfikator musi być wcześniej sprawdzony (`manifest_chunks` to robi).
    [[nodiscard]] std::filesystem::path manifest_path(const ManifestRef& m) const;
    [[nodiscard]] std::filesystem::path chunk_path(const crypto::Md5Digest& md5c) const;
    // Pełna kontrola bajtów (MD5 skompresowanego = nazwa, inflate z limitem, MD5 po dekompresji, gdy znane);
    // nigdy po samym rozmiarze.
    [[nodiscard]] ChunkState check_chunk(const gog::CdnChunk& c) const;

private:
    explicit GogGuiArchive(std::filesystem::path root) : root_(std::move(root)) {}
    std::filesystem::path root_;
};

}  // namespace es::srv::gog_adopt
