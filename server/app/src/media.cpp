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

std::expected<std::optional<infra::MediaFile>, api::ErrorCode> MediaService::gog_logo(
    std::string_view product_id) {
    auto file = store_->gog_logo(product_id);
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

std::expected<api::MediaPlanPage, api::ErrorCode> MediaService::plan(std::int64_t user_id,
                                                                     std::int64_t device_id,
                                                                     std::size_t limit) {
    auto page = store_->plan(user_id, device_id, limit);
    if (!page) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*page);
}

std::expected<void, api::ErrorCode> MediaService::report(std::int64_t device_id,
                                                         const api::DeviceMediaReport& report,
                                                         std::int64_t now_ms) {
    auto r = store_->report(device_id, report, now_ms);
    if (!r) {
        return std::unexpected(r.error().code == infra::MediaErrc::invalid ? api::ErrorCode::validation_failed
                                                                           : api::ErrorCode::internal);
    }
    return {};
}

std::expected<api::ArtChoicePage, api::ErrorCode> MediaService::art_choices(std::int64_t user_id,
                                                                            std::int64_t since) {
    auto page = store_->art_choices(user_id, since);
    if (!page) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*page);
}

std::expected<void, api::ErrorCode> MediaService::save_art_choices(std::int64_t user_id,
                                                                   const api::ArtChoiceReport& report) {
    if (!store_->save_art_choices(user_id, report)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return {};
}

std::expected<api::GameSeriesPage, api::ErrorCode> MediaService::series(std::int64_t user_id,
                                                                        std::int64_t since) {
    auto page = store_->series(user_id, since);
    if (!page) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*page);
}

std::expected<api::GameSeriesPage, api::ErrorCode> MediaService::lookup_series(const api::SeriesLookup& ask,
                                                                               std::int64_t now_ms) {
    auto answer = store_->lookup_series(ask, now_ms);
    if (!answer) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const bool working = recogniser_ && recogniser_(answer->added);
    answer->page.more = working && answer->open;
    return std::move(answer->page);
}

std::expected<void, api::ErrorCode> MediaService::save_series(std::int64_t user_id,
                                                              const api::GameSeriesReport& report) {
    if (!store_->save_series(user_id, report)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return {};
}

std::expected<api::CollectionPage, api::ErrorCode> MediaService::collections(std::int64_t user_id,
                                                                             std::int64_t since) {
    auto page = store_->collections(user_id, since);
    if (!page) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*page);
}

std::expected<void, api::ErrorCode> MediaService::save_collections(std::int64_t user_id,
                                                                   const api::CollectionReport& report) {
    if (!store_->save_collections(user_id, report)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return {};
}

std::expected<api::AccountSettings, api::ErrorCode> MediaService::settings(std::int64_t user_id) {
    auto all = store_->settings(user_id);
    if (!all) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return std::move(*all);
}

std::expected<void, api::ErrorCode> MediaService::save_settings(std::int64_t user_id,
                                                                const api::AccountSettings& changes) {
    const auto saved = store_->save_settings(user_id, changes);
    if (!saved) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (!*saved) {
        return std::unexpected(api::ErrorCode::limit_exceeded);
    }
    return {};
}

std::expected<api::SecretVault, api::ErrorCode> MediaService::secret_vault(std::int64_t user_id) {
    auto vault = store_->secret_vault(user_id);
    if (!vault) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (!*vault) {
        return std::unexpected(api::ErrorCode::not_found);
    }
    return std::move(**vault);
}

std::expected<void, api::ErrorCode> MediaService::save_secret_vault(std::int64_t user_id,
                                                                    const api::SecretVault& vault) {
    const auto saved = store_->save_secret_vault(user_id, vault);
    if (!saved || !*saved) {
        return std::unexpected(saved ? api::ErrorCode::conflict : api::ErrorCode::internal);
    }
    return {};
}

std::expected<void, api::ErrorCode> MediaService::reset_secret_vault(std::int64_t user_id,
                                                                     const api::SecretVaultReset& reset) {
    const auto done = store_->reset_secret_vault(user_id, reset.vault_id, reset.next);
    if (!done || !*done) {
        return std::unexpected(done ? api::ErrorCode::conflict : api::ErrorCode::internal);
    }
    return {};
}

std::expected<void, api::ErrorCode> MediaService::forget(std::int64_t device_id) {
    if (!store_->forget(device_id)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::app
