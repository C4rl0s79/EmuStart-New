#pragma once

// Serwowanie grafik (`GET /media/{sha256}?v=`, ADR 0020): tylko warianty z magazynu, czyli wynik ponownego
// kodowania (T-66). ETag = SHA-256 zwracanych bajtów, więc 304 nie wymaga czytania pliku.

#include "es/api/dto.hpp"
#include "es/srv/infra/media_store.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::app {

class MediaService {
public:
    explicit MediaService(infra::MediaStore& store) noexcept : store_(&store) {}

    // `validation_failed` dla hasha spoza wzorca, `internal` dla bazy; `nullopt` = brak grafiki lub wariantu.
    [[nodiscard]] std::expected<std::optional<infra::MediaFile>, api::ErrorCode> find(
        std::string_view sha256_hex, api::MediaVariant variant);
    // `internal`, gdy pliku brak albo jego treść nie zgadza się z hashem.
    [[nodiscard]] std::expected<std::string, api::ErrorCode> read(const infra::MediaFile& file) const;

private:
    infra::MediaStore* store_;
};

}  // namespace es::srv::app
