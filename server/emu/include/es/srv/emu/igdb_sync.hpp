#pragma once
// Serie i daty premier gier serwera z IGDB i Wikidaty (8-56, ADR 0020): serwer pyta raz kluczem z panelu, a
// wynik (`game_series`, wspólny) dostają wszyscy gracze, także bez własnego klucza.

#include "es/catalog/igdb.hpp"
#include "es/db/sqlite.hpp"
#include "es/imgdec/image_decoder.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/infra/media_store.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace es::srv::emu {

// Zadanie `description_resolve` z tym celem: dane gier z IGDB.
inline constexpr std::string_view kIgdbTarget = "igdb";

// Okładki i tła gier, które ich nie mają (8-60, 8-83). `fetch` pobiera i dekoduje plik; `invalid` = plik nie
// do użycia, każdy inny błąd = serwer obrazów nie odpowiada.
struct IgdbCovers {
    infra::MediaStore* store = nullptr;
    std::function<imgdec::MediaResult<imgdec::ReencodedImage>(const std::string& url)> fetch;
};

// Jedna paczka gier; kończy, gdy nie ma czego rozpoznawać. `query` pusta = brak klucza, nic do zrobienia. Gra
// już rozpoznana (także przez klienta) zostaje bez zmian, „brak serii” jest sprawdzany ponownie po 30 dniach.
[[nodiscard]] app::JobStep igdb_step(app::JobContext& c, db::Database& db, const catalog::IgdbQuery& query,
                                     const catalog::ArtSend& send, std::int64_t now_ms,
                                     const IgdbCovers& covers = {});

}  // namespace es::srv::emu
