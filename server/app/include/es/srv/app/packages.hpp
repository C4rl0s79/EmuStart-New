#pragma once

// Serwowanie pakietów (ADR 0002, openapi `getPackageIndex`, `getManifest`, `getChunk`, `checkUpdates`):
// tylko wersje `current` i niewygasłe `retiring`; wersja wycofana `revoke now` daje 410 od razu (T-86).
// Wszystkie wejścia z sieci (id pakietu, hashe) są sprawdzane tutaj, zanim dotkną magazynu.

#include "es/api/dto.hpp"
#include "es/api/errors.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/content_store.hpp"

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::app {

struct ChunkBody {
    infra::ChunkFile file;  // postać przechowywana (`comp`), wysyłana strumieniem
    api::ChunkCompression comp = api::ChunkCompression::none;
    std::uint64_t size = 0;  // rozmiar po dekompresji
};

// Wywołujący trzyma `db_mutex` (jak każda trasa), więc podręczny zbiór ChunkSetów nie ma własnej blokady.
class PackageService {
public:
    explicit PackageService(infra::ContentStore& store) noexcept : store_(&store) {}

    // `index_sha256` (hex) wersji `current`; nullopt = brak pakietu albo `current`. Złe id →
    // `validation_failed`.
    [[nodiscard]] std::expected<std::optional<std::string>, api::ErrorCode> current_index(
        std::string_view package_id);
    // Bajty indeksu o danym hashu (hex z `current_index`).
    [[nodiscard]] std::expected<std::string, api::ErrorCode> index_bytes(std::string_view index_hex);
    // Manifest, jeśli należy do wersji do serwowania; nullopt → 404.
    [[nodiscard]] std::expected<std::optional<std::string>, api::ErrorCode> manifest(std::string_view sha_hex,
                                                                                     domain::UnixMs now);
    // Chunk wersji: `not_found` (pakiet albo chunk spoza magazynu), `version_gone`, `chunk_not_in_version`.
    [[nodiscard]] std::expected<ChunkBody, api::ErrorCode> chunk(std::string_view package_id,
                                                                 std::string_view index_hex,
                                                                 std::string_view chunk_hex,
                                                                 domain::UnixMs now);
    [[nodiscard]] std::expected<api::UpdateCheckResponse, api::ErrorCode> check(
        const api::UpdateCheckRequest& req);

private:
    static constexpr std::size_t kMaxCachedSets = 64;

    infra::ContentStore* store_;
    // Wersja jest niezmienna, więc jej ChunkSet też: cache bez unieważniania, czyszczony w całości po
    // limicie.
    std::map<domain::Id, std::shared_ptr<const infra::ChunkSet>> sets_;
};

}  // namespace es::srv::app
