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

#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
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

    std::mutex mutex_;
    std::map<crypto::Sha256Digest, int> counts_;
};

// Stan przebiegu GC między paczkami (punkt kontrolny zadania `gc`).
struct GcRun {
    domain::Id run_id = 0;
    domain::Id max_version_id = 0;  // najwyższe `package_versions.id` w chwili zamrożenia
    std::uint64_t position = 0;     // następny wpis zamrożonej listy
    friend bool operator==(const GcRun&, const GcRun&) = default;
};

struct StoredChunk {
    crypto::Sha256Digest sha256{};
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
    api::ChunkCompression comp = api::ChunkCompression::none;
    api::ChunkLocation location = api::ChunkLocation::store;
    std::filesystem::path path;  // plik chunka w postaci przechowywanej (`store` albo `gog_chunk`)
};

// Otwarty plik chunka `store` do wysyłki strumieniem (ARCHITECTURE §5): rozmiar sprawdzony, treść nie czytana
// (sprawdza ją klient). Dzierżawa trzyma chunk z dala od GC, dopóki żyje ten obiekt.
struct ChunkFile {
    std::ifstream in;
    std::uint64_t csize = 0;
    ChunkLease lease;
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
    // `dir` = `<server_data>/store`.
    ContentStore(std::filesystem::path dir, Database& db) : dir_(std::move(dir)), db_(&db) {}

    // Chunk w postaci przechowywanej (`chunk.csize` bajtów, `chunk.comp`). Ten sam SHA-256 drugi raz nic nie
    // zmienia.
    [[nodiscard]] ContentResult<void> put_chunk(const manifest::Chunk& chunk,
                                                std::span<const std::uint8_t> stored);
    // Kanoniczne bajty EsManifest; każdy chunk musi już być w magazynie. Zwraca SHA-256 dokumentu.
    [[nodiscard]] ContentResult<crypto::Sha256Digest> put_manifest(std::string_view canonical);
    // Kanoniczne bajty EsIndex pakietu `package_id`; każdy manifest jednostki musi już być w magazynie i
    // zgadzać się z wpisem indeksu (R3-02). Tworzy pakiet (gdy nowy), wersję `staging`, `version_units` i
    // ChunkSet wersji. Ten sam indeks drugi raz zwraca istniejącą wersję.
    [[nodiscard]] ContentResult<domain::Id> stage_version(std::string_view canonical_index,
                                                          std::string_view package_id, std::string_view title,
                                                          domain::UnixMs now);
    // `staging` → `current`; poprzednia `current` → `retiring` z `retire_after = now + grace_ms`. Jedna
    // transakcja. Wersja w innym stanie → `invalid`.
    [[nodiscard]] ContentResult<void> commit_version(domain::Id version_id, domain::UnixMs now,
                                                     domain::UnixMs grace_ms);
    // Lokalizacja chunka do serwowania; nullopt = brak.
    [[nodiscard]] ContentResult<std::optional<StoredChunk>> find_chunk(const crypto::Sha256Digest& sha);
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
    // Plik chunka `store` w postaci przechowywanej, otwarty po kontroli rozmiaru `csize`.
    [[nodiscard]] ContentResult<ChunkFile> open_chunk(const StoredChunk& chunk);
    // `POST /updates/check`: `changed` = inny `index_sha256` wersji `current`, `gone` = brak pakietu albo
    // `current`. Bez zapisu.
    [[nodiscard]] ContentResult<api::UpdateCheckResponse> check_updates(
        const std::vector<api::PackageVersionRef>& items);
    // `revoke now` (T-86): wersja → `retired` z `revoked_at`, od razu niedostępna. Jeśli była `current`,
    // najnowsza niewycofana `retiring` wraca do `current`; bez niej pakiet nie ma `current`. Jedna
    // transakcja.
    [[nodiscard]] ContentResult<void> revoke_now(domain::Id version_id, domain::UnixMs now);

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
    // Wiersze `chunks` (`gog_chunk`, `zlib`) i `chunk_md5c` dla chunka zapisanego `write_gog_chunk`.
    [[nodiscard]] ContentResult<void> record_gog_chunk(const GogChunk& chunk);
    // Dedupe: SHA-256 chunka o kluczu `(md5c, csize, size)` z wierszem w `chunks`; nullopt = brak.
    [[nodiscard]] ContentResult<std::optional<crypto::Sha256Digest>> find_gog_chunk(
        const crypto::Md5Digest& md5c, std::uint64_t csize, std::uint64_t size);
    // Treść chunka po dekompresji ze sprawdzeniem rozmiaru i SHA-256 (`store` albo `gog_chunk`; bez bazy).
    [[nodiscard]] ContentResult<std::vector<std::uint8_t>> read_chunk_data(const StoredChunk& chunk) const;

    // ----------------------------------------------------------------------------- GC (ARCHITECTURE §6.4)
    // Fazy 1–3: wygasłe `retiring` → `retired`; chunki `store`, `gog_chunk` (gdy jest magazyn GOG) i
    // manifesty spoza wersji `current`, `staging`, `retiring` → zamrożona lista `gc/<run_id>.bin` i wiersz
    // `gc_runs`. Wołający zapewnia wyłączność z zapisem magazynu (przesłane, a jeszcze nie w wersji,
    // wyglądają jak śmieci).
    [[nodiscard]] ContentResult<GcRun> gc_freeze(domain::UnixMs now);
    // Faza 4: do `batch` wpisów od `run.position`. Pomija czytane chunki i treść wersji dodanych po
    // zamrożeniu. Zwraca stan po paczce albo nullopt, gdy lista się skończyła.
    [[nodiscard]] ContentResult<std::optional<GcRun>> gc_delete(const GcRun& run, std::size_t batch);
    // Faza 5: pliki indeksów i ChunkSetów wersji `retired`, lista zamrożona, `gc_runs.phase = done`.
    [[nodiscard]] ContentResult<void> gc_finish(domain::Id run_id, domain::UnixMs now,
                                                std::string_view error = {});

private:
    [[nodiscard]] DbResult<void> remove_gog_chunk(const crypto::Sha256Digest& sha);

    std::filesystem::path dir_;
    Database* db_;
    ReadLeases leases_;
    std::optional<std::filesystem::path> gog_root_;
};

}  // namespace es::srv::infra
