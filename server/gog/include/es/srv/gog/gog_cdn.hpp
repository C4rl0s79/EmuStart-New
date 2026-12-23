#pragma once

// Formaty GOG content-system v2 bez sieci (ARCHITECTURE §6.4 pkt 3, koncepcje GogGui `_cs_get_zlib`,
// `_collect_depot_groups`, `depot_group_key`, `strip_secrets`): dekodowanie dokumentu (zlib albo czysty JSON,
// z limitem), meta buildu, manifest depotu, klucz jednostki. Wszystko, co przychodzi z GOG, jest niezaufane:
// identyfikatory, ścieżki i rozmiary są sprawdzane tutaj, zanim cokolwiek trafi na dysk albo do bazy.

#include "es/crypto/hash.hpp"
#include "es/srv/gog/gog_auth.hpp"

#include <boost/json/object.hpp>
#include <boost/json/value.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace es::srv::gog {

inline constexpr std::size_t kMaxMetaBytes = std::size_t{16} << 20U;
// Wpisy `depots` w meta buildu: wszystkie DLC ze sklepu × języki (Dying Light: 1107); do pakietu trafiają
// tylko gra i posiadane DLC, ograniczone osobno przez `manifest::kMaxUnits` (5c-13).
inline constexpr std::size_t kMaxMetaDepots = 8192;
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
// Adres meta buildu v2 do pobrania z `link` z listy buildów: ścieżka `/content-system/v2/meta/ab/cd/<hash>`
// na dowolnym hoście https (GOG podaje `cdn.gog.com`, `gog-cdn-fastly.gog.com`, host gry, np.
// `gog-cdn-cp77.gcdn.co`). Plik jest adresowany skrótem, więc spoza `cdn.gog.com` pobieramy go ze stałego
// `kManifestBase` — serwer nie łączy się z hostem z odpowiedzi; nullopt = inny kształt adresu.
[[nodiscard]] std::optional<std::string> v2_meta_url(std::string_view link);
// Ścieżka względna od GOG: NFC (GOG podaje część nazw w NFD, 5c-28) i `common::safe_rel`; nullopt =
// odrzucona.
[[nodiscard]] std::optional<std::string> gog_rel(std::string_view rel);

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

// Depoty gry i posiadanych DLC (`dlcs` posortowane), bez powtórzeń: to samo dla pobierania i
// planu.
[[nodiscard]] std::vector<MetaDepot> owned_depots(const BuildMeta& meta, std::string_view pid,
                                                  std::span<const std::string> dlcs);

struct CdnChunk {
    crypto::Md5Digest md5c{};              // MD5 skompresowanego = nazwa pliku
    std::optional<crypto::Md5Digest> md5;  // MD5 po dekompresji (gdy podany)
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
};

inline constexpr std::size_t kMaxSfcFiles = 200'000;  // małych plików w jednym kontenerze (R5-03)

struct SfcRef {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct CdnFile {
    std::string path;  // postać safe_rel z separatorem `/`
    bool support = false;
    std::vector<CdnChunk> chunks;  // przy `sfc`: mikrochunki (zapas, gdy wycinek nie pasuje; mogą być puste)
    std::optional<SfcRef> sfc;     // treść w kontenerze SFC depotu
    std::size_t container = 0;     // ustawia GogIngest: indeks kontenera w jego stanie pracy
};

struct DepotContent {
    std::vector<CdnFile> files;
    std::vector<CdnChunk> sfc;  // chunki `smallFilesContainer` (puste = brak kontenera)
};

// `DepotFile` z manifestu depotu (katalogi pomijane) i kontener SFC. Ścieżka spoza safe_rel →
// validation_failed. Plik z `sfcRef` bez kontenera, mikrochunki o innej sumie rozmiarów niż `sfcRef.size`,
// kontener ponad `ContentStore::kMaxSfcBytes` albo ponad `kMaxSfcFiles` małych plików → unsupported_format.
[[nodiscard]] GogResult<DepotContent> parse_depot_manifest(const boost::json::value& v);

// Wycinek pliku pasuje do rozpakowanego kontenera: mieści się w nim, a każdy mikrochunk z `md5` ma to MD5 na
// swoim miejscu w wycinku (ADR 0016: zgodne w 28 249 / 28 249 plików próbki).
[[nodiscard]] bool slice_matches(const CdnFile& file, std::span<const std::uint8_t> container);

// Klucz jednostki EsIndex dla grupy depotów (≤ 256 znaków): `<pid>:<16 hex SHA-256 pełnego klucza grupy>`.
[[nodiscard]] std::string unit_key(const MetaDepot& d);

// ----------------------------------------------------------------------------------- build v1 (5a-6)
// Gra v1 trzyma wszystkie pliki produktu w jednym `main.bin`; serwer przepisuje je na chunki 1 MiB w
// kształcie v2 (koncepcja konwersji GogGui), więc dalej działa ścieżka v2 z 5a-4.
inline constexpr std::string_view kV1Prefix = "https://cdn.gog.com/content-system/v1/manifests/";
// Ten sam katalog na drugim hoście CDN (test live 2026-12-08: `link` buildów v1 wskazuje fastly).
inline constexpr std::string_view kV1PrefixFastly =
    "https://gog-cdn-fastly.gog.com/content-system/v1/manifests/";
inline constexpr std::uint64_t kV1Chunk = std::uint64_t{1} << 20U;  // bajtów treści na chunk (jak w v2)
inline constexpr std::uint64_t kV1Span = std::uint64_t{16} << 20U;  // jedno zapytanie Range najwyżej tyle
inline constexpr std::uint64_t kV1Gap = std::uint64_t{256}
                                        << 10U;  // przerwa między plikami: pobrana i odrzucona

struct V1Repository {
    boost::json::object meta;                      // meta w kształcie v2 (dla `parse_meta`)
    std::string timestamp;                         // katalog buildu na CDN
    std::string base;                              // adres katalogu `repository.json`
    std::map<std::string, std::string> manifests;  // id manifestu v2 → nazwa pliku manifestu v1
    std::map<std::string, std::string> redist;     // id zależności → `targetDir` (puste = bez przeniesienia)
};

// `repository.json` buildu v1 (`link` = `kV1Prefix…/repository.json`) → meta v2. Depoty z `redist` →
// zależności
// (`meta.dependencies` i `v1RedistTargets` z `targetDir`), tylko Windows; właściciel depotu = `pid`, gdy jest
// w `gameIDs`, inaczej pierwszy; języki przez `v1_language`; id manifestu = `v1_manifest_id`.
[[nodiscard]] GogResult<V1Repository> parse_v1_repository(const boost::json::value& v, std::string_view link,
                                                          std::string_view pid);

struct V1File {
    std::string path;  // safe_rel z `/`
    bool support = false;
    std::string gid;  // produkt, którego `main.bin` trzyma treść
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::optional<crypto::Md5Digest> md5;
};

// Manifest depotu v1 (`depot.files`). Katalogi pominięte; plik `support` bez prefiksu `<gameID>/`. R5-03:
// liczba plików, rozmiar pliku, offset + rozmiar bez przepełnienia, zakresy jednego `main.bin` bez
// częściowego nakładania się (te same dozwolone), pusty plik z niepustym MD5 → unsupported_format.
[[nodiscard]] GogResult<std::vector<V1File>> parse_v1_manifest(const boost::json::value& v,
                                                               std::string_view owner);

// Nazwa języka v1 („english”, „polish”) → kod (tablica GogGui); nieznana → małe litery, `neutral` → `*`.
[[nodiscard]] std::string v1_language(std::string_view name);
// Stały identyfikator przepisanego manifestu (ten sam co w archiwum GogGui).
[[nodiscard]] std::string v1_manifest_id(std::string_view gid, std::string_view timestamp,
                                         std::string_view name);

using V1Key = std::tuple<std::string, std::uint64_t, std::uint64_t>;  // (gid, offset, size)

// Zapytania Range jednego `main.bin`: pliki (offset, rozmiar) po kolei.
struct V1Unit {
    std::string gid;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> files;
};
// Unikalne niepuste zakresy po kolei; sąsiad odległy o ≤ `kV1Gap` dołącza, dopóki całość ≤ `kV1Span`; plik
// większy niż `kV1Span` sam (pobierany kilkoma zapytaniami).
[[nodiscard]] std::vector<V1Unit> v1_units(std::vector<V1Key> keys);

// ------------------------------------------------------------------------------- zależności (5a-7)
inline constexpr std::string_view kDependencyMetaBase =
    "https://gog-cdn-fastly.gog.com/content-system/v2/dependencies/meta/";

// Narzędzia Galaxy pomijane mimo wpisu w zależnościach gry (decyzja 2026-12-08). Flaga `internal`
// repozytorium nie rozróżnia ich od zależności gier (ma ją też DOSBox, nGlide, QuickTime), więc jest
// ignorowana.
inline constexpr std::array<std::string_view, 3> kGalaxyTools{"ISI", "SuspendLauncher", "language_setup"};

struct Dependency {
    std::string id;          // `dependencyId`, np. MSVC2017_x64
    std::string manifest;    // 32 hex
    bool installer = false;  // `executable.path` niepuste: pakiet `gogr:<id>`; inaczej pliki do katalogu gry
    std::vector<std::string> bitness;
};

// `[A-Za-z0-9_-]{1,64}` (wyrażenie `gogr:` z es-manifest-v1).
[[nodiscard]] bool valid_dependency_id(std::string_view id) noexcept;
// Manifest repozytorium zależności (`depots[]`); id spoza wyrażenia, manifest nie 32 hex →
// unsupported_format.
[[nodiscard]] GogResult<std::vector<Dependency>> parse_dependency_repository(const boost::json::value& v);
// v1: ścieżki zależności przeniesione pod `target` (koncepcja `_v1_redist_manifest` GogGui); bez zmian, gdy
// `target` puste albo wszystkie ścieżki już są pod nim.
void move_under(std::vector<CdnFile>& files, std::string_view target);

}  // namespace es::srv::gog
