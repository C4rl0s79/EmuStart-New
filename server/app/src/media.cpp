#include "es/srv/app/media.hpp"

#include "es/crypto/hex.hpp"

#include <algorithm>
#include <cstring>

namespace es::srv::app {

std::expected<std::optional<infra::MediaFile>, api::ErrorCode> MediaService::find(std::string_view sha256_hex,
                                                                                  api::MediaVariant variant) {
    const bool hex_lower = sha256_hex.size() == 64 && std::ranges::all_of(sha256_hex, [](char c) {
                               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                           });
    if (!hex_lower) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    const auto bytes = crypto::from_hex(sha256_hex);
    if (!bytes || bytes->size() != 32) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    crypto::Sha256Digest digest{};
    std::memcpy(digest.data(), bytes->data(), digest.size());
    auto file = store_->find(digest, variant);
    if (!file) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*file);
}

std::expected<std::string, api::ErrorCode> MediaService::read(const infra::MediaFile& file) const {
    auto bytes = store_->read(file);
    if (!bytes) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*bytes);
}

}  // namespace es::srv::app
