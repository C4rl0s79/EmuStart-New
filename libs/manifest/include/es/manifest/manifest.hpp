#pragma once

// EsManifest v1 i EsIndex v1 (docs/spec/es-manifest-v1.md §3, §4, §5, §8). Odczyt jest ścisły (postać
// kanoniczna, schemat bez pól dodatkowych, walidacja), zapis zawsze kanoniczny. Budowa (`make_*`) sortuje
// tablice i liczy sumy, potem waliduje tak samo jak odczyt.

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/manifest/errors.hpp"

#include <boost/json/value.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::manifest {

using Digest = crypto::Sha256Digest;

inline constexpr std::uint64_t kMaxChunkSize = std::uint64_t{32} * 1024U * 1024U;
inline constexpr std::uint64_t kMaxFileSize = std::uint64_t{1} << 48U;
inline constexpr std::size_t kMaxFiles = 500'000;
inline constexpr std::size_t kMaxChunks = 4'000'000;
inline constexpr std::size_t kMaxUnits = 1024;
inline constexpr std::size_t kMaxRequires = 64;
inline constexpr std::size_t kMaxUnitKeyChars = 256;
inline constexpr std::size_t kMaxReleaseLabelChars = 64;

// Najwyższy dopuszczalny `csize` chunka zlib o danym `size` (§3).
[[nodiscard]] constexpr std::uint64_t max_zlib_csize(std::uint64_t size) noexcept {
    return size + size / 1000U + 64U;
}

struct Chunk {
    Digest sha256{};  // SHA-256 bajtów po dekompresji
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
    api::ChunkCompression comp = api::ChunkCompression::none;
    friend bool operator==(const Chunk&, const Chunk&) = default;
};

struct File {
    std::string path;  // postać kanoniczna safe_rel (separator `/`)
    std::uint64_t size = 0;
    Digest sha256{};
    std::vector<api::FileFlag> flags;  // posortowane, unikalne
    std::vector<Chunk> chunks;         // posortowane po offset
    friend bool operator==(const File&, const File&) = default;
    [[nodiscard]] bool has_flag(api::FileFlag f) const noexcept;
};

struct Unit {
    api::UnitKind kind = api::UnitKind::files;
    std::string key;
    friend bool operator==(const Unit&, const Unit&) = default;
};

struct EsManifest {
    Unit unit;
    std::vector<File> files;  // posortowane po fold(path)
    std::uint64_t size = 0;
    std::uint64_t chunks_total = 0;
    friend bool operator==(const EsManifest&, const EsManifest&) = default;
};

// Buduje manifest: sortuje pliki po fold(path) i chunki po offset, liczy `size` i `chunks_total`, waliduje.
[[nodiscard]] MResult<EsManifest> make_manifest(Unit unit, std::vector<File> files);
[[nodiscard]] MResult<void> validate(const EsManifest& m);
[[nodiscard]] MResult<EsManifest> parse_manifest(std::string_view bytes);
[[nodiscard]] std::string serialize(const EsManifest& m);  // waliduj przed zapisem; zapis zawsze kanoniczny
[[nodiscard]] Digest document_hash(std::string_view canonical_bytes);

// Klucz porządku i unikalności ścieżek (§2: proste składanie C+S jak NTFS, es_common::fold_path_utf8). Jedno
// miejsce, w którym biblioteka składa wielkość liter.
[[nodiscard]] MResult<std::string> fold_path(std::string_view path);

// ---------------------------------------------------------------------------------------------- EsIndex
struct IndexUnit {
    std::string key;
    api::UnitKind kind = api::UnitKind::files;
    Digest manifest{};                      // sha256 kanonicznych bajtów EsManifest
    std::vector<std::string> languages;     // BCP 47, posortowane, unikalne; puste = wszystkie
    std::optional<std::string> product_id;  // produkt GOG (baza albo DLC)
    std::optional<std::string> os;          // np. "windows"
    std::vector<std::string> bitness;       // posortowane, unikalne
    std::uint64_t size = 0;                 // = EsManifest.size
    std::uint64_t csize = 0;                // suma csize wszystkich wpisów chunków (z powtórzeniami)
    std::uint64_t files = 0;                // liczba plików
    friend bool operator==(const IndexUnit&, const IndexUnit&) = default;
};

struct EsIndex {
    api::PackageKind package_kind = api::PackageKind::gog_game;
    std::string package_id;
    std::string release_label;
    api::ReleaseSourceType source_type = api::ReleaseSourceType::gog_build;
    boost::json::object source_fields;            // pola `release.source` zależne od typu (bez `type`)
    std::string install_dir;                      // jeden segment ścieżki
    std::vector<std::string> requires_;           // id pakietów, posortowane, unikalne
    std::vector<IndexUnit> units;                 // posortowane po key, unikalne
    std::optional<boost::json::value> signature;  // zarezerwowane (O-3): zachowywane bajt w bajt
    friend bool operator==(const EsIndex&, const EsIndex&) = default;
};

[[nodiscard]] MResult<void> validate(const EsIndex& index);
[[nodiscard]] MResult<EsIndex> parse_index(std::string_view bytes);
[[nodiscard]] std::string serialize(const EsIndex& index);
// Id pakietu zgodne z wyrażeniem rodzaju (C-24).
[[nodiscard]] bool valid_package_id(api::PackageKind kind, std::string_view id) noexcept;

// R3-02: manifest pobrany dla jednostki `unit_key` należy do indeksu — hash bajtów, klucz, rodzaj, rozmiary.
[[nodiscard]] MResult<EsManifest> check_manifest_for_unit(const EsIndex& index, std::string_view unit_key,
                                                          std::string_view manifest_bytes);
// Indeks należy do oczekiwanego pakietu (T-41).
[[nodiscard]] MResult<void> check_index_package(const EsIndex& index, std::string_view expected_package_id);
// Wpis jednostki indeksu opisujący manifest (rozmiary i hash z jego kanonicznych bajtów).
[[nodiscard]] IndexUnit describe_unit(const EsManifest& m, std::string_view canonical_bytes);

}  // namespace es::manifest
