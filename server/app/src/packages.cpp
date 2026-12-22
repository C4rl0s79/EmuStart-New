#include "es/srv/app/packages.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"

#include <charconv>
#include <utility>

namespace es::srv::app {

namespace {

std::unexpected<api::ErrorCode> err(api::ErrorCode code) {
    return std::unexpected(code);
}

// Błąd magazynu w odpowiedzi HTTP: brak lub uszkodzenie pliku to błąd serwera, nie klienta.
std::unexpected<api::ErrorCode> internal() {
    return err(api::ErrorCode::internal);
}

}  // namespace

std::expected<std::optional<std::string>, api::ErrorCode> PackageService::current_index(
    std::string_view package_id) {
    if (!api::package_kind_of(package_id)) {
        return err(api::ErrorCode::validation_failed);
    }
    const auto sha = store_->current_index(package_id);
    if (!sha) {
        return internal();
    }
    if (!*sha) {
        return std::nullopt;
    }
    return crypto::to_hex(**sha);
}

std::expected<std::string, api::ErrorCode> PackageService::index_bytes(std::string_view index_hex) {
    const auto sha = crypto::sha256_from_hex(index_hex);
    if (!sha) {
        return err(api::ErrorCode::validation_failed);
    }
    auto bytes = store_->read_index(*sha);
    if (!bytes) {
        return internal();
    }
    return std::move(*bytes);
}

std::expected<std::optional<std::string>, api::ErrorCode> PackageService::manifest(std::string_view sha_hex,
                                                                                   domain::UnixMs now) {
    const auto sha = crypto::sha256_from_hex(sha_hex);
    if (!sha) {
        return err(api::ErrorCode::validation_failed);
    }
    const auto servable = store_->manifest_servable(*sha, now);
    if (!servable) {
        return internal();
    }
    if (!*servable) {
        return std::nullopt;
    }
    auto bytes = store_->read_manifest(*sha);
    if (!bytes) {
        return internal();
    }
    return std::move(*bytes);
}

std::expected<ChunkBody, api::ErrorCode> PackageService::chunk(std::string_view package_id,
                                                               std::string_view index_hex,
                                                               std::string_view chunk_hex,
                                                               domain::UnixMs now) {
    const auto index_sha = crypto::sha256_from_hex(index_hex);
    const auto chunk_sha = crypto::sha256_from_hex(chunk_hex);
    if (!api::package_kind_of(package_id) || !index_sha || !chunk_sha) {
        return err(api::ErrorCode::validation_failed);
    }
    const auto version = store_->servable_version(package_id, *index_sha, now);
    if (!version) {
        return internal();
    }
    if (!version->package_known) {
        return err(api::ErrorCode::not_found);
    }
    if (!version->version_id) {
        return err(api::ErrorCode::version_gone);
    }
    const domain::Id id = *version->version_id;
    if (api::package_kind_of(package_id) == api::PackageKind::rom) {
        return rom_chunk(package_id, id, *chunk_sha);
    }
    auto it = sets_.find(id);
    if (it == sets_.end()) {
        auto set = store_->chunk_set(id);
        if (!set) {
            return internal();
        }
        if (sets_.size() >= kMaxCachedSets) {
            sets_.clear();
        }
        it = sets_.emplace(id, std::make_shared<const infra::ChunkSet>(std::move(*set))).first;
    }
    if (!it->second->contains(*chunk_sha)) {
        return err(api::ErrorCode::chunk_not_in_version);
    }
    const infra::ChunkLease lease = store_->lease(*chunk_sha);  // GC nie usunie chunka w trakcie odczytu
    const auto stored = store_->find_chunk(*chunk_sha);
    if (!stored) {
        return internal();
    }
    if (!*stored) {
        return err(api::ErrorCode::not_found);
    }
    return open(**stored);
}

std::expected<ChunkBody, api::ErrorCode> PackageService::rom_chunk(std::string_view package_id,
                                                                   domain::Id version_id,
                                                                   const crypto::Sha256Digest& sha) {
    auto it = roms_.find(version_id);
    if (it == roms_.end()) {
        auto files = store_->single_manifest(version_id);
        if (!files) {
            return internal();
        }
        if (roms_.size() >= kMaxCachedRoms) {
            roms_.clear();
        }
        RomFiles rom{std::move(*files), {}};
        for (std::size_t f = 0; f < rom.files.files.size(); ++f) {
            for (std::size_t c = 0; c < rom.files.files[f].chunks.size(); ++c) {
                rom.chunks.try_emplace(rom.files.files[f].chunks[c].sha256, f, c);
            }
        }
        it = roms_.emplace(version_id, std::move(rom)).first;
    }
    const auto at = it->second.chunks.find(sha);
    if (at == it->second.chunks.end()) {
        return err(api::ErrorCode::chunk_not_in_version);
    }
    const manifest::File& file = it->second.files.files[at->second.first];
    const std::string_view number = package_id.substr(package_id.find(':') + 1);
    domain::Id variant = 0;
    std::from_chars(number.data(), number.data() + number.size(), variant);
    const auto stored =
        store_->find_rom_chunk(variant, file.path, file.sha256, file.chunks[at->second.second]);
    if (!stored) {
        return internal();
    }
    if (!*stored) {
        return err(api::ErrorCode::not_found);
    }
    return open(**stored);
}

std::expected<ChunkBody, api::ErrorCode> PackageService::open(const infra::StoredChunk& stored) {
    // Dzierżawa wycinka i wszystkich części kontenera przed zwolnieniem `db_mutex` (GC nie usunie
    // `gog_chunk`).
    const infra::ChunkLease stored_lease = store_->lease_stored(stored);
    // Otwarcie pliku bez blokady bazy; dzierżawa w `ChunkFile` chroni chunk przed GC do końca wysyłki.
    auto file = DbLock::unlocked([&] { return store_->open_chunk(stored); });
    if (!file && stored.location == api::ChunkLocation::root_file &&
        file.error().code == infra::ContentErrc::invalid) {
        // ADR 0016: plik w korzeniu zmieniony poza serwerem → `changed`, 404.
        if (auto r = store_->mark_root_file_changed(stored.file_object); !r) {
            return internal();
        }
        return err(api::ErrorCode::not_found);
    }
    if (!file) {
        return internal();
    }
    return ChunkBody{std::move(*file), stored.comp, stored.size};
}

std::expected<api::UpdateCheckResponse, api::ErrorCode> PackageService::check(
    const api::UpdateCheckRequest& req) {
    auto res = store_->check_updates(req.items);
    if (!res) {
        return internal();
    }
    return std::move(*res);
}

}  // namespace es::srv::app
