#pragma once

// Magazyn treści pakietów (ADR 0003, ADR 0016; docs/db/server-schema.md „Pakiety i magazyn treści”):
// chunki, manifesty i indeksy pod `<server_data>/store/` oraz wersje pakietów w `staging → current →
// retiring`. Każdy zapis jest sprawdzany przed przyjęciem: chunk przez SHA-256 treści po dekompresji z
// limitem
// (`verify_chunk`), manifest i indeks przez ścisły odczyt kanoniczny. Manifest bez któregoś chunka i indeks
// bez któregoś manifestu są odrzucane, więc wersja w bazie zawsze ma komplet treści. Nazwy plików pochodzą
// wyłącznie z SHA-256. Najpierw pliki (atomowo), potem wiersze: przerwanie zostawia najwyżej osierocone pliki
// (sprząta je GC), nigdy wiersz bez pliku.

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

private:
    // shortcut: plik czytany do pamięci (32 MB na 1 mln chunków) zamiast mmap; mmap albo tabela po benchmarku
    // ChunkSet kontra tabela przy `/updates/check` (ETAPY, Etap 3).
    std::vector<crypto::Sha256Digest> keys_;
};

struct StoredChunk {
    std::uint64_t size = 0;
    std::uint64_t csize = 0;
    api::ChunkCompression comp = api::ChunkCompression::none;
    api::ChunkLocation location = api::ChunkLocation::store;
    std::filesystem::path path;  // tylko `store`: plik chunka w postaci przechowywanej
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

private:
    std::filesystem::path dir_;
    Database* db_;
};

}  // namespace es::srv::infra
