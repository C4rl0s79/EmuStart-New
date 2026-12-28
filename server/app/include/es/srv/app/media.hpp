#pragma once

// Serwowanie grafik (`GET /media/{sha256}?v=`, ADR 0020): tylko warianty z magazynu, czyli wynik ponownego
// kodowania (T-66). ETag = SHA-256 zwracanych bajtów, więc 304 nie wymaga czytania pliku.

#include "es/api/dto.hpp"
#include "es/srv/infra/media_store.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace es::srv::app {

class MediaService {
public:
    explicit MediaService(infra::MediaStore& store) noexcept : store_(&store) {}

    // `validation_failed` dla hasha spoza wzorca, `internal` dla bazy; `nullopt` = brak grafiki lub wariantu.
    [[nodiscard]] std::expected<std::optional<infra::MediaFile>, api::ErrorCode> find(
        std::string_view sha256_hex, api::MediaVariant variant);
    // `internal`, gdy pliku brak albo jego treść nie zgadza się z hashem.
    [[nodiscard]] std::expected<std::string, api::ErrorCode> read(const infra::MediaFile& file) const;
    // Logo gry GOG dla panelu; nullopt = gra jeszcze bez grafik.
    [[nodiscard]] std::expected<std::optional<infra::MediaFile>, api::ErrorCode> gog_logo(
        std::string_view product_id);
    // Plan lokalnej kopii grafik urządzenia i raport, co już ma (ADR 0020); `internal` dla bazy.
    [[nodiscard]] std::expected<api::MediaPlanPage, api::ErrorCode> plan(std::int64_t user_id,
                                                                         std::int64_t device_id,
                                                                         std::size_t limit);
    [[nodiscard]] std::expected<void, api::ErrorCode> report(std::int64_t device_id,
                                                             const api::DeviceMediaReport& report,
                                                             std::int64_t now_ms);
    // Wybór grafik u dostawców (7-3).
    [[nodiscard]] std::expected<api::ArtChoicePage, api::ErrorCode> art_choices(std::int64_t user_id,
                                                                                std::int64_t since);
    [[nodiscard]] std::expected<void, api::ErrorCode> save_art_choices(std::int64_t user_id,
                                                                       const api::ArtChoiceReport& report);
    // Serie gier (7-7).
    [[nodiscard]] std::expected<api::GameSeriesPage, api::ErrorCode> series(std::int64_t user_id,
                                                                            std::int64_t since);
    [[nodiscard]] std::expected<void, api::ErrorCode> save_series(std::int64_t user_id,
                                                                  const api::GameSeriesReport& report);
    // Gry ze Steama (8-58). `more` = serwer jeszcze rozpoznaje część z nich.
    [[nodiscard]] std::expected<api::GameSeriesPage, api::ErrorCode> lookup_series(
        const api::SeriesLookup& ask, std::int64_t now_ms);
    // Rozpoznawanie w IGDB; `start` = są nowe tytuły. Zwraca, czy zadanie pracuje albo zaraz ruszy.
    void set_recogniser(std::function<bool(bool start)> f) { recogniser_ = std::move(f); }
    // Kolekcje gracza (7-7b).
    [[nodiscard]] std::expected<api::CollectionPage, api::ErrorCode> collections(std::int64_t user_id,
                                                                                 std::int64_t since);
    [[nodiscard]] std::expected<void, api::ErrorCode> save_collections(std::int64_t user_id,
                                                                       const api::CollectionReport& report);
    // Ustawienia gracza (6d-2).
    [[nodiscard]] std::expected<api::AccountSettings, api::ErrorCode> settings(std::int64_t user_id);
    [[nodiscard]] std::expected<void, api::ErrorCode> save_settings(std::int64_t user_id,
                                                                    const api::AccountSettings& changes);
    // Brak paczki = `not_found`; inna, niż zakłada zapis = `conflict`.
    [[nodiscard]] std::expected<api::SecretVault, api::ErrorCode> secret_vault(std::int64_t user_id);
    [[nodiscard]] std::expected<void, api::ErrorCode> save_secret_vault(std::int64_t user_id,
                                                                        const api::SecretVault& vault);
    [[nodiscard]] std::expected<void, api::ErrorCode> reset_secret_vault(std::int64_t user_id,
                                                                         const api::SecretVaultReset& reset);
    [[nodiscard]] std::expected<void, api::ErrorCode> forget(std::int64_t device_id);

private:
    infra::MediaStore* store_;
    std::function<bool(bool)> recogniser_;
};

}  // namespace es::srv::app
