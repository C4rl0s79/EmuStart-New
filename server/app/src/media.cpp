#include "es/srv/app/media.hpp"

#include "es/crypto/hex.hpp"

#include <algorithm>
#include <cstring>

namespace es::srv::app {

std::expected<std::optional<infra::MediaFile>, api::ErrorCode> MediaService::find(std::string_view sha256_hex,
                                                                                  api::MediaVariant variant) {
    const auto digest = crypto::sha256_from_hex(sha256_hex);
    if (!digest) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto file = store_->find(*digest, variant);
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
