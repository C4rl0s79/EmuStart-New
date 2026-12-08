#pragma once

// Formaty GOG content-system v2 bez sieci (ARCHITECTURE §6.4 pkt 3, koncepcje GogGui `_cs_get_zlib`,
// `_collect_depot_groups`, `depot_group_key`, `strip_secrets`): dekodowanie dokumentu (zlib albo czysty JSON,
// z limitem), meta buildu, manifest depotu, klucz jednostki. Wszystko, co przychodzi z GOG, jest niezaufane:
// identyfikatory, ścieżki i rozmiary są sprawdzane tutaj, zanim cokolwiek trafi na dysk albo do bazy.

#include "es/crypto/hash.hpp"
#include "es/srv/gog/gog_auth.hpp"

#include <boost/json/value.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::gog {

inline constexpr std::size_t kMaxMetaBytes = std::size_t{16} << 20U;
inline constexpr std::size_t kMaxDepotManifestBytes = std::size_t{256} << 20U;  // R5-03
inline constexpr std::string_view kMetaPrefix = "https://cdn.gog.com/content-system/v2/meta/";
inline constexpr std::string_view kManifestBase = "https://gog-cdn-fastly.gog.com/content-system/v2/meta/";

// zlib (nagłówek RFC 1950) albo czysty JSON (niektóre serwery CDN), wynik ≤ `limit` bajtów.
[[nodiscard]] GogResult<boost::json::value> decode_document(std::span<const std::uint8_t> bytes,
                                                            std::size_t limit);
// Kopia bez kluczy z sekretami (tokeny, ciasteczka, `secure_link`…), rekurencyjnie (R5-05).
[[nodiscard]] boost::json::value strip_secrets(const boost::json::value& v);

// `ab/cd/<hash>` dla hasha hex (32 albo 64 znaki, małe litery); nullopt = niepoprawny.
[[nodiscard]] std::optional<std::string> galaxy_path(std::string_view hex);

struct MetaDepot {
    std::string product_id;
    std::vector<std::string> languages;  // posortowane, unikalne, bez `*` (puste = wszystkie)
    std::vector<std::string> bitness;    // posortowane, unikalne: `32`, `64`
    bool gog_depot = false;
    std::string manifest;  // hex 32
};

struct BuildMeta {
    std::string install_dir;  // jeden segment safe_rel
    std::vector<MetaDepot> depots;
    std::vector<std::string> dependencies;                           // tylko zapisane (redist: 5a-7)
    std::vector<std::pair<std::string, std::string>> product_names;  // (pid, nazwa)
};

// Meta buildu v2. Brak `depots`, zły manifest albo katalog instalacji → unsupported_format.
[[nodiscard]] GogResult<BuildMeta> parse_meta(const boost::json::value& v);

struct CdnChunk {
    crypto::Md5Digest md5c{};              // MD5 skompresowanego = nazwa pliku
    std::optional<crypto::Md5Digest> md5;  // MD5 po dekompresji (gdy podany)
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
};

struct CdnFile {
    std::string path;  // postać safe_rel z separatorem `/`
    bool support = false;
    std::vector<CdnChunk> chunks;
};

// `DepotFile` z manifestu depotu (katalogi pomijane). Plik z `sfcRef` bez własnych chunków o rozmiarze
// `sfcRef.size` → unsupported_format (kontener SFC: 5a-5). Ścieżka spoza safe_rel → validation_failed.
[[nodiscard]] GogResult<std::vector<CdnFile>> parse_depot_manifest(const boost::json::value& v);

// Klucz jednostki EsIndex dla grupy depotów (≤ 256 znaków): `<pid>:<16 hex SHA-256 pełnego klucza grupy>`.
[[nodiscard]] std::string unit_key(const MetaDepot& d);

}  // namespace es::srv::gog
