#pragma once

// Magazyn treści pakietów (ADR 0003, ADR 0016; docs/db/server-schema.md „Pakiety i magazyn treści”):
// chunki, manifesty i indeksy pod `<server_data>/store/` oraz wersje pakietów w `staging → current →
// retiring`. Każdy zapis jest sprawdzany przed przyjęciem: chunk przez SHA-256 treści po dekompresji z
// limitem
// (`verify_chunk`), manifest i indeks przez ścisły odczyt kanoniczny. Manifest bez któregoś chunka i indeks
// bez któregoś manifestu są odrzucane, więc wersja w bazie zawsze ma komplet treści. Nazwy plików pochodzą
// wyłącznie z SHA-256. Najpierw pliki (atomowo), potem wiersze: przerwanie zostawia najwyżej osierocone pliki
// (sprząta je GC), nigdy wiersz bez pliku.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

enum class ContentErrc {
    invalid,  // dane niezgodne z formatem, hashem albo stanem wersji
    missing,  // brak chunka albo manifestu, do którego odwołuje się dokument
    io_error,
    db_error,
};

struct ContentError {
    ContentErrc code = ContentErrc::io_error;
    std::string message;
};

template <class T>
using ContentResult = std::expected<T, ContentError>;

// Przynależność chunków do wersji (ADR 0003, koncepcja ChunkSet): posortowane, unikalne 32-bajtowe SHA-256
// w pliku `chunksets/<version_id>.bin`; SHA-256 pliku jest w bazie, więc podmiana na dysku jest wykrywana.
class ChunkSet {
public:
    // Sortuje, usuwa duplikaty i zapisuje atomowo. Zwraca SHA-256 zapisanego pliku.
    [[nodiscard]] static ContentResult<crypto::Sha256Digest> write(const std::filesystem::path& file,
                                                                   std::vector<crypto::Sha256Digest> keys);
    // Odczyt ze sprawdzeniem SHA-256, rozmiaru (wielokrotność 32) i ścisłego porządku.
    [[nodiscard]] static ContentResult<ChunkSet> open(const std::filesystem::path& file,
                                                      const crypto::Sha256Digest& expected);

    [[nodiscard]] bool contains(const crypto::Sha256Digest& sha) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return keys_.size(); }
    [[nodiscard]] const std::vector<crypto::Sha256Digest>& keys() const noexcept { return keys_; }

private:
    // shortcut: plik czytany do pamięci (32 MB na 1 mln chunków; benchmark 2026-12-01: otwarcie 48 ms, 1 mln
    // wyszukiwań 341 ms, ADR 0003); mmap, gdy pomiar pamięci przy pełnym magazynie przekroczy 512 MB.
    std::vector<crypto::Sha256Digest> keys_;
};

// Dzierżawy odczytu chunków (T-87): GC nie usuwa chunka, dopóki ktoś go czyta. Dzierżawa żyje, dopóki żyje
// zwrócony obiekt (także po skończeniu metody, np. na czas strumienia). Bezpieczne wątkowo.
using ChunkLease = std::shared_ptr<const void>;

class ReadLeases {
public:
    [[nodiscard]] ChunkLease acquire(const crypto::Sha256Digest& sha);
    // Czy jakikolwiek chunk jest teraz czytany (wysyłka do klienta); bramka zadań w tle.
    [[nodiscard]] bool any() const {
        const std::scoped_lock lock(mutex_);
        return !counts_.empty();
    }
    // `remove` wołane pod blokadą dzierżaw, tylko gdy chunk nie jest czytany: nowa dzierżawa nie wejdzie
    // między sprawdzeniem a usunięciem. Zwraca, czy wołano `remove`.
    template <class Remove>
    bool remove_if_unleased(const crypto::Sha256Digest& sha, Remove&& remove) {
        const std::scoped_lock lock(mutex_);
        if (counts_.contains(sha)) {
            return false;
        }
        std::forward<Remove>(remove)();
        return true;
    }

private:
    void release(const crypto::Sha256Digest& sha) noexcept;

    mutable std::mutex mutex_;
    std::map<crypto::Sha256Digest, int> counts_;
};

// Stan przebiegu GC między paczkami (punkt kontrolny zadania `gc`).
struct GcRun {
    domain::Id run_id = 0;
    domain::Id max_version_id = 0;  // najwyższe `package_versions.id` w chwili zamrożenia
    std::uint64_t position = 0;     // następny wpis zamrożonej listy
    std::uint64_t total = 0;        // długość zamrożonej listy (postęp zadania)
    friend bool operator==(const GcRun&, const GcRun&) = default;
};

struct StoredChunk {
    crypto::Sha256Digest sha256{};
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
    api::ChunkCompression comp = api::ChunkCompression::none;
    api::ChunkLocation location = api::ChunkLocation::store;
    std::filesystem::path path;  // plik chunka w postaci przechowywanej (`store` albo `gog_chunk`)
    // `sfc_slice`: kontener (SHA-256 rozpakowanej treści, rozmiar, jego chunki `gog_chunk` po kolei) i
    // offset.
    crypto::Sha256Digest sfc{};
    std::uint64_t sfc_size = 0;
    std::uint64_t offset = 0;
    std::vector<StoredChunk> sfc_parts;
    // `root_file`: obiekt pliku (`path` = korzeń + ścieżka względna, `offset` = początek zakresu) i stan
    // pliku z chwili indeksowania; inny rozmiar albo czas zmiany przy serwowaniu → plik `changed`, chunk 404.
    domain::Id file_object = 0;
    std::uint64_t file_size = 0;
    std::int64_t file_mtime_ns = 0;
};

// Plik w korzeniu biblioteki (ADR 0016 `root_file`), np. extras GOG: chunki po `kRootChunk` od początku
// pliku.
struct RootFile {
    std::filesystem::path root;  // korzeń `gog` (jeden w bazie)
    std::string rel;             // ścieżka względna, separator `/`
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;
    crypto::Sha256Digest sha256{};
    std::vector<crypto::Sha256Digest> chunks;  // po kolei; ostatni krótszy
};

// Chunk do wysyłki strumieniem (ARCHITECTURE §5): plik (`store`, `gog_chunk`; rozmiar sprawdzony, treść
// sprawdza klient) albo wycinek kontenera SFC w pamięci (SHA-256 sprawdzony przed wysłaniem). Dzierżawa
// trzyma chunk (i chunki kontenera) z dala od GC, dopóki żyje ten obiekt.
struct ChunkFile {
    std::unique_ptr<std::istream> in;
    std::uint64_t csize = 0;
    ChunkLease lease;
};

// Wczytanie tabel chunków z każdym indeksem do pamięci podręcznej SQLite (5d-27). Klucze są losowe, więc
// brakująca strona to odczyt z dysku przy każdym zapisie rekordu. Zapytanie musi używać kolumny danego
// indeksu: przy `count(*)` i samej sumie SQLite wybiera inny, mniejszy indeks (sprawdzone EXPLAIN QUERY
// PLAN).
inline constexpr std::array<db::Sql, 6> kChunkWarmQueries{
    "SELECT sum(size) FROM chunks NOT INDEXED",
    "SELECT sum(csize) FROM chunk_md5c NOT INDEXED WHERE md5c > x''",
    "SELECT count(sha256) FROM chunk_md5c INDEXED BY chunk_md5c_sha256",
    "SELECT count(loc_file_id) FROM chunks INDEXED BY chunks_loc_file_id",
    "SELECT count(loc_sfc) FROM chunks INDEXED BY chunks_loc_sfc",
    "SELECT sum(verified_at) FROM chunks INDEXED BY chunks_loc_kind_verified_at",
};

// Wycinek małego pliku w kontenerze SFC (ADR 0016).
struct SfcSlice {
    crypto::Sha256Digest sha256{};
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

// Rozpakowane kontenery SFC w pamięci, najdawniej używane wypadają po przekroczeniu limitu bajtów (decyzja
// użytkownika 2026-12-08: 1 GiB). Bezpieczne wątkowo.
class SfcCache {
public:
    explicit SfcCache(std::size_t limit) noexcept : limit_(limit) {}
    [[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> get(const crypto::Sha256Digest& id);
    void put(const crypto::Sha256Digest& id, std::shared_ptr<const std::vector<std::uint8_t>> data);
    [[nodiscard]] std::size_t bytes() const;

private:
    mutable std::mutex mutex_;
    std::size_t limit_;
    std::size_t bytes_ = 0;
    std::list<std::pair<crypto::Sha256Digest, std::shared_ptr<const std::vector<std::uint8_t>>>>
        lru_;  // najnowszy z przodu
    std::map<crypto::Sha256Digest, decltype(lru_)::iterator> index_;
};

// Chunk `gog_chunk` do weryfikacji w tle (ADR 0016, warstwa 3): plik `<gog_root>/chunks/…/<md5c>`.
struct GogVerifyItem {
    crypto::Sha256Digest sha256{};
    crypto::Md5Digest md5c{};
    std::uint64_t csize = 0;
};

// Chunk GOG (ADR 0016, `gog_chunk`): blob zlib z CDN pod `<gog_root>/chunks/<ab>/<cd>/<md5c>`, klucz dedupe
// `(md5c, csize, size)` (T-47).
struct GogChunk {
    crypto::Md5Digest md5c{};
    std::uint64_t csize = 0;
    std::uint64_t size = 0;
    crypto::Sha256Digest sha256{};
    friend bool operator==(const GogChunk&, const GogChunk&) = default;
};

class ContentStore {
public:
    static constexpr std::size_t kSfcCacheBytes = std::size_t{1} << 30U;
    static constexpr std::uint64_t kMaxSfcBytes = std::uint64_t{256} << 20U;  // jeden kontener (R5-03)

    // `dir` = `<server_data>/store`.
    ContentStore(std::filesystem::path dir, Database& db) : dir_(std::move(dir)), db_(&db) {}

    // Chunk w postaci przechowywanej (`chunk.csize` bajtów, `chunk.comp`). Ten sam SHA-256 drugi raz nic nie
    // zmienia.
    [[nodiscard]] ContentResult<void> put_chunk(const manifest::Chunk& chunk,
                                                std::span<const std::uint8_t> stored);
    // Kanoniczne bajty EsManifest; każdy chunk musi już być w magazynie i być opisany tak, jak jest zapisany
    // (`size`, `csize`, `comp`; inaczej `invalid`). Zwraca SHA-256 dokumentu.
    // `root_files`: pliki pakietu `rom:` zostają w korzeniu, więc ich chunków nie ma w `chunks` (ADR 0021).
    [[nodiscard]] ContentResult<crypto::Sha256Digest> put_manifest(std::string_view canonical,
                                                                   bool root_files = false);
    // Kanoniczne bajty EsIndex pakietu `package_id`; każdy manifest jednostki musi już być w magazynie i
    // zgadzać się z wpisem indeksu (R3-02). Tworzy pakiet (gdy nowy), wersję `staging`, `version_units` i
    // ChunkSet wersji. Ten sam indeks drugi raz zwraca istniejącą wersję.
    [[nodiscard]] ContentResult<domain::Id> stage_version(std::string_view canonical_index,
                                                          std::string_view package_id, std::string_view title,
                                                          domain::UnixMs now);
    // `staging` albo `retiring` (w okresie łaski) → `current`; poprzednia `current` → `retiring` z
    // `retire_after = now + grace_ms`. Jedna transakcja. Wersja w innym stanie (`revoked`, `retired`) →
    // `invalid`. `keep_previous`: poprzednia zostaje bez terminu, do następnej wersji (emulatory
    // samodzielne, 8-45); starsze od niej kończą okres łaski.
    [[nodiscard]] ContentResult<void> commit_version(domain::Id version_id, domain::UnixMs now,
                                                     domain::UnixMs grace_ms, bool keep_previous = false);
    // Wersja, którą `revoke_now` przywróci po wycofaniu `current`; nullopt = nie ma do czego wrócić.
    struct PreviousVersion {
        domain::Id id = 0;
        std::string label;
    };
    [[nodiscard]] ContentResult<std::optional<PreviousVersion>> previous_version(std::string_view package_id);
    // `csize` i `comp` każdego chunka z magazynu: ta sama treść bywa zapisana w innej postaci niż w źródle
    // (wycinek SFC bez kompresji, a wcześniej chunk GOG `zlib`), a klient dostaje postać zapisaną (5c-22).
    // Brak = `missing`.
    [[nodiscard]] ContentResult<void> match_stored(std::vector<manifest::File>& files);
    // Lokalizacja chunka do serwowania; nullopt = brak.
    [[nodiscard]] ContentResult<std::optional<StoredChunk>> find_chunk(const crypto::Sha256Digest& sha);
    // Manifest wersji z jedną jednostką (pakiety `rom:`).
    [[nodiscard]] ContentResult<manifest::EsManifest> single_manifest(domain::Id version_id);
    // Chunk pliku `path` wersji ROM-u `variant_id` w korzeniu; nullopt = pliku nie ma albo ma już inną treść
    // niż `file_sha256` z manifestu.
    [[nodiscard]] ContentResult<std::optional<StoredChunk>> find_rom_chunk(
        domain::Id variant_id, std::string_view path, const crypto::Sha256Digest& file_sha256,
        const manifest::Chunk& chunk);
    // ChunkSet wersji (plik sprawdzony z SHA-256 z bazy).
    [[nodiscard]] ContentResult<ChunkSet> chunk_set(domain::Id version_id);

    // ------------------------------------------------------------------- serwowanie (ADR 0002, openapi)
    // `index_sha256` wersji `current` pakietu; nullopt = brak pakietu albo wersji `current`.
    [[nodiscard]] ContentResult<std::optional<crypto::Sha256Digest>> current_index(
        std::string_view package_id);
    // Wersja `index_sha256` pakietu, jeśli wolno ją serwować: `current` albo `retiring` z `retire_after >
    // now` (wycofana `revoke now` jest `retired`). `package_known = false` → nieznany pakiet (404),
    // `version_id` puste przy znanym pakiecie → wersja niedostępna (410).
    struct VersionLookup {
        bool package_known = false;
        std::optional<domain::Id> version_id;
    };
    [[nodiscard]] ContentResult<VersionLookup> servable_version(std::string_view package_id,
                                                                const crypto::Sha256Digest& index_sha,
                                                                domain::UnixMs now);
    // Czy manifest należy do co najmniej jednej wersji do serwowania.
    [[nodiscard]] ContentResult<bool> manifest_servable(const crypto::Sha256Digest& sha, domain::UnixMs now);
    // Bajty dokumentu z dysku po sprawdzeniu SHA-256 (`io_error`, gdy pliku brak albo zmienił się).
    [[nodiscard]] ContentResult<std::string> read_index(const crypto::Sha256Digest& sha) const;
    [[nodiscard]] ContentResult<std::string> read_manifest(const crypto::Sha256Digest& sha) const;
    // Dzierżawa odczytu chunka; brać przed `find_chunk`, żeby GC nie usunął go w trakcie.
    [[nodiscard]] ChunkLease lease(const crypto::Sha256Digest& sha) { return leases_.acquire(sha); }
    // Dzierżawa odczytu chunka oraz wszystkich jego części kontenera (`sfc_parts`); brać pod `db_mutex`
    // przed wejściem w `DbLock::unlocked`.
    [[nodiscard]] ChunkLease lease_stored(const StoredChunk& chunk) {
        auto leases = std::make_shared<std::vector<ChunkLease>>();
        leases->reserve(1 + chunk.sfc_parts.size());
        leases->push_back(leases_.acquire(chunk.sha256));
        for (const StoredChunk& p : chunk.sfc_parts) {
            leases->push_back(leases_.acquire(p.sha256));
        }
        return leases;
    }
    // Plik chunka `store` w postaci przechowywanej, otwarty po kontroli rozmiaru `csize`.
    [[nodiscard]] ContentResult<ChunkFile> open_chunk(const StoredChunk& chunk);
    // `POST /updates/check`: `changed` = inny `index_sha256` wersji `current`, `gone` = brak pakietu albo
    // `current`. Bez zapisu.
    [[nodiscard]] ContentResult<api::UpdateCheckResponse> check_updates(
        const std::vector<api::PackageVersionRef>& items);
    // `revoke now` (T-86): wersja → `retired` z `revoked_at`, od razu niedostępna. Jeśli była `current`,
    // najnowsza niewycofana `retiring` wraca do `current`; bez niej pakiet nie ma `current`. Jedna
    // transakcja.
    // `also` = zmiany, które mają wejść razem z wycofaniem; `false` cofa całość.
    [[nodiscard]] ContentResult<void> revoke_now(domain::Id version_id, domain::UnixMs now,
                                                 const std::function<bool()>& also = {});
    // Usunięcie pakietu z magazynu: wersja `current` przechodzi w `retiring` z okresem łaski (trwające
    // pobieranie się dokończy), pakiet bez `current` (klienci dostają `gone`); pliki usuwa potem GC.
    [[nodiscard]] ContentResult<void> retire_package(std::string_view package_id, domain::UnixMs now,
                                                     domain::UnixMs grace_ms);

    // -------------------------------------------------------------------------- magazyn GOG (ADR 0016)
    // `<gog_root>`; nullopt = brak magazynu GOG: chunki `gog_chunk` nie są serwowane ani sprzątane. Ustawiane
    // przy starcie (przed wątkami), potem tylko czytane.
    void set_gog_root(std::optional<std::filesystem::path> root) { gog_root_ = std::move(root); }
    [[nodiscard]] const std::optional<std::filesystem::path>& gog_root() const noexcept { return gog_root_; }
    // `chunks/<ab>/<cd>/<md5c hex>` względem `<gog_root>`.
    [[nodiscard]] static std::filesystem::path gog_chunk_rel(const crypto::Md5Digest& md5c);
    // Pełna weryfikacja bajtów chunka GOG bez bazy i zapisu (wolno wołać bez `db_mutex`): MD5 skompresowanego
    // = `md5c`, inflate z limitem i dokładnym rozmiarem `size`, MD5 po dekompresji (gdy znane), SHA-256.
    [[nodiscard]] static ContentResult<GogChunk> verify_gog_chunk(
        std::span<const std::uint8_t> stored, const crypto::Md5Digest& md5c, std::uint64_t size,
        const std::optional<crypto::Md5Digest>& md5);
    // Zapis atomowy sprawdzonych bajtów do `<gog_root>` (nadpisuje: plik pod tą nazwą mógł być uszkodzony).
    // Bez bazy.
    [[nodiscard]] ContentResult<void> write_gog_chunk(const crypto::Md5Digest& md5c,
                                                      std::span<const std::uint8_t> stored) const;
    // Zapis atomowy pliku pomocniczego pod `<gog_root>` (manifesty depotów, stan pobierania); `rel` względna,
    // bez `..`. Bez bazy.
    [[nodiscard]] ContentResult<void> write_gog_file(const std::filesystem::path& rel,
                                                     std::span<const std::uint8_t> bytes) const;
    // Wiersze `chunks` (`gog_chunk`, `zlib`) i `chunk_md5c` dla chunka zapisanego `write_gog_chunk`;
    // `verified_at` = kiedy treść sprawdzono (przy pobraniu: teraz — `gog_verify` nie czyta go ponownie od
    // razu).
    [[nodiscard]] ContentResult<void> record_gog_chunk(const GogChunk& chunk, std::int64_t verified_at);
    // Jak `record_gog_chunk`, ale cała paczka w jednej transakcji (5d-13: zapis po chunku ~30 ms × 150–250
    // chunków paczki stał przed następną paczką, ~23% czasu).
    [[nodiscard]] ContentResult<void> record_gog_chunks(std::span<const GogChunk> chunks,
                                                        std::int64_t verified_at);
    // Rozmiar chunka `root_file` (ADR 0016: zakresy 1 MiB).
    static constexpr std::uint64_t kRootChunk = std::uint64_t{1} << 20U;
    // Czas zmiany pliku w ns (porównywany przy serwowaniu); nullopt = brak pliku.
    [[nodiscard]] static std::optional<std::int64_t> file_mtime_ns(const std::filesystem::path& file);
    // Plik już zapisany w korzeniu `gog` → `file_objects`, `root_file_paths` i chunki `root_file` w jednej
    // transakcji; poprzedni obiekt pod tą ścieżką traci chunki i dostaje stan `missing`. Zwraca id obiektu.
    [[nodiscard]] ContentResult<domain::Id> record_root_file(const RootFile& file, domain::UnixMs now);
    // Plik w korzeniu zmieniony poza serwerem (`open_chunk` → `invalid`): stan `changed`, chunki nie są
    // serwowane.
    [[nodiscard]] ContentResult<void> mark_root_file_changed(domain::Id file_object);
    // ------------------------------------------------------------------ weryfikacja w tle (5b-4a)
    // Po nagłym wyłączeniu: chunki z ostatnich `window_ms` pracy mogły nie dotrzeć na nośnik, więc idą do
    // weryfikacji jako pierwsze. Wynik: ile.
    [[nodiscard]] ContentResult<int> recheck_last_gog_chunks(std::int64_t window_ms);
    // Chunki `gog_chunk` z `verified_at` pustym albo `< before`, najpierw nigdy niesprawdzone, potem
    // najstarsze; najwyżej `limit` plików i (poza pierwszym) `max_bytes` bajtów, posortowane po nazwie pliku.
    [[nodiscard]] ContentResult<std::vector<GogVerifyItem>> gog_verify_batch(domain::UnixMs before,
                                                                             std::size_t limit,
                                                                             std::uint64_t max_bytes);
    [[nodiscard]] ContentResult<void> mark_verified(std::span<const crypto::Sha256Digest> chunks,
                                                    domain::UnixMs now);
    // Chunk o nazwie pliku `md5c` (przegląd katalogów); nullopt = plik bez wiersza (sierota).
    [[nodiscard]] ContentResult<std::optional<GogVerifyItem>> gog_chunk_named(const crypto::Md5Digest& md5c);
    // Zły chunk: wiersze `chunks`, `chunk_md5c` i plik(i) usunięte (jeśli nikt go nie czyta; inaczej nic i
    // pusta lista — następny przebieg). Zwraca id produktów (`gog:<pid>` → `pid`), których wersja `current`
    // używa chunka wprost albo przez wycinek SFC kontenera.
    [[nodiscard]] ContentResult<std::vector<std::string>> drop_gog_chunk(const crypto::Sha256Digest& sha);
    // Czy treść o tym SHA-256 jest wycinkiem SFC w bazie (`sfc_slice`, 5b-4b: mikrochunek GogGui zbędny).
    [[nodiscard]] ContentResult<bool> is_sfc_slice(const crypto::Sha256Digest& sha);
    // Czy trwa wysyłka chunka do klienta (bramka zadań w tle).
    [[nodiscard]] bool serving() const { return leases_.any(); }

    // Dedupe: SHA-256 chunka o kluczu `(md5c, csize, size)` z wierszem w `chunks`; nullopt = brak.
    [[nodiscard]] ContentResult<std::optional<crypto::Sha256Digest>> find_gog_chunk(
        const crypto::Md5Digest& md5c, std::uint64_t csize, std::uint64_t size);
    // Kontener SFC i wycinki jego małych plików (`sfc_slice`); chunki kontenera muszą już mieć wiersze.
    [[nodiscard]] ContentResult<void> record_sfc(const crypto::Sha256Digest& container, std::uint64_t size,
                                                 std::span<const crypto::Sha256Digest> parts,
                                                 std::span<const SfcSlice> slices);
    // Treść chunka po dekompresji ze sprawdzeniem rozmiaru i SHA-256 (`store`, `gog_chunk`, `sfc_slice`; bez
    // bazy).
    [[nodiscard]] ContentResult<std::vector<std::uint8_t>> read_chunk_data(const StoredChunk& chunk) const;
    // Jak `read_chunk_data`, ale chunk GOG bez ponownego SHA-256 (tylko rozmiar po dekompresji) — dla skrótów
    // plików zaraz po pobraniu, gdy chunk sprawdzono przy zapisie (5d-19: procesor serwera). Zła treść daje
    // zły skrót pliku, który odrzuca klient przy instalacji i weryfikacja magazynu.
    [[nodiscard]] ContentResult<std::vector<std::uint8_t>> read_chunk_data_trusted(
        const StoredChunk& chunk) const;

    // ----------------------------------------------------------------------------- GC (ARCHITECTURE §6.4)
    // Fazy 1–3: wygasłe `retiring` → `retired`; chunki `store`, `gog_chunk` (gdy jest magazyn GOG) i
    // manifesty spoza wersji `current`, `staging`, `retiring` → zamrożona lista `gc/<run_id>.bin` i wiersz
    // `gc_runs`. Wołający zapewnia wyłączność z zapisem magazynu (przesłane, a jeszcze nie w wersji,
    // wyglądają jak śmieci).
    // `pause` jest wołane co kilkadziesiąt wersji: wołający może wtedy wpuścić klientów do bazy.
    [[nodiscard]] ContentResult<GcRun> gc_freeze(domain::UnixMs now, const std::function<void()>& pause = {});
    // Zgoda na pierwsze usuwanie (8-102): do niej GC nic nie usuwa.
    [[nodiscard]] ContentResult<bool> gc_held();
    [[nodiscard]] ContentResult<void> gc_allow();
    // Wersje, które usunie najbliższy przebieg; lista od największych, liczba i rozmiar dla wszystkich.
    [[nodiscard]] ContentResult<api::AdminUnused> gc_preview(domain::UnixMs now);
    // Faza 4: do `batch` wpisów od `run.position`. Pomija czytane chunki i treść wersji dodanych po
    // zamrożeniu. Zwraca stan po paczce albo nullopt, gdy lista się skończyła.
    [[nodiscard]] ContentResult<std::optional<GcRun>> gc_delete(const GcRun& run, std::size_t batch);
    // AUD-06: pliki chunków starsze niż próg trwających zapisów; sam dysk, bez bazy (wołać bez blokady).
    [[nodiscard]] std::vector<crypto::Sha256Digest> old_chunk_files() const;
    // Usuwa z tej listy pliki bez wiersza w bazie (przerwany zapis przed INSERT).
    [[nodiscard]] ContentResult<void> remove_stray_chunks(std::span<const crypto::Sha256Digest> files);
    // Faza 5: pliki indeksów i ChunkSetów wersji `retired`, lista zamrożona, `gc_runs.phase = done`.
    [[nodiscard]] ContentResult<void> gc_finish(domain::Id run_id, domain::UnixMs now,
                                                std::string_view error = {});

private:
    // Zapis pod `<gog_root>` (5d-21): `flushed` = wymuszenie na nośnik (pliki pomocnicze), bez = chunk GOG.
    [[nodiscard]] ContentResult<void> write_gog(const std::filesystem::path& rel,
                                                std::span<const std::uint8_t> bytes, bool flushed) const;
    [[nodiscard]] DbResult<void> remove_gog_chunk(const crypto::Sha256Digest& sha);
    // Rozpakowany kontener wycinka (z pamięci podręcznej albo złożony z chunków i sprawdzony SHA-256).
    [[nodiscard]] ContentResult<std::shared_ptr<const std::vector<std::uint8_t>>> sfc_container(
        const StoredChunk& slice) const;
    // Dopisuje do posortowanego zbioru chunki kontenerów wycinków, które w nim są (żywy wycinek = żywy
    // kontener).
    [[nodiscard]] DbResult<void> add_sfc_parts(std::vector<crypto::Sha256Digest>& sorted);

    std::filesystem::path dir_;
    Database* db_;
    ReadLeases leases_;
    mutable SfcCache sfc_cache_{kSfcCacheBytes};
    std::optional<std::filesystem::path> gog_root_;
};

}  // namespace es::srv::infra
