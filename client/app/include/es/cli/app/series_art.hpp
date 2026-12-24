#pragma once

// Ilustracje serii z serwera (8-6): lista `GET /series-art`, obrazy `GET /series-art/{id}`. Każdy obraz
// przechodzi przez `es-imgdec` i trafia do `data/images/<file(id)>`. Lista zostaje na dysku, więc kafelki
// działają bez serwera.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/imgdec/image_decoder.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <vector>

namespace es::cli::app {

class SeriesArt {
public:
    using Decode = std::function<imgdec::MediaResult<imgdec::ReencodedImage>(std::span<const std::uint8_t>,
                                                                             const imgdec::DecodeRequest&)>;
    enum class Got : std::uint8_t { saved, skipped, limited };

    // `images` = lokalna kopia grafik, `index` = plik z ostatnią listą serwera.
    SeriesArt(std::filesystem::path images, std::filesystem::path index);

    [[nodiscard]] const std::vector<api::SeriesArtItem>& items() const noexcept { return items_; }
    // Nazwa pliku w `images`. Nie samo `id`: katalog jest wspólny, a `id` podaje serwer i mógłby wskazać
    // cudzy plik.
    [[nodiscard]] static std::string file(const api::SeriesArtItem& item);
    [[nodiscard]] bool present(const api::SeriesArtItem& item) const;
    // Nowa lista z serwera; obrazy, których już na niej nie ma, znikają z dysku.
    [[nodiscard]] ClientResult<void> refresh(Session& session);
    // `skipped` = serwer nie ma już pliku albo nie jest to obraz; `limited` = ponowić później.
    [[nodiscard]] ClientResult<Got> fetch(Session& session, const api::SeriesArtItem& item,
                                          const Decode& decode);

private:
    std::filesystem::path images_;
    std::filesystem::path index_;
    std::vector<api::SeriesArtItem> items_;
};

}  // namespace es::cli::app
