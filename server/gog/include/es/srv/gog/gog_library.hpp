#pragma once

// Gra GOG w bibliotece i jej opisy (Etap 5a-9, ADR 0012). `ensure_game`: wiersz `games` (`source = gog`) i
// `game_ext_ids(gog, pid)` dla gry bazowej; tę samą funkcję wywoła przejęcie archiwum (5b). `refresh`: opisy
// `en` i `pl` z `description.full` v1, z kluczami `product_description_N` / `product_feature_N` rozwiązanymi
// przez `resolve_description`. Błąd sieci przerywa odświeżenie: zapisane opisy zostają.

#include "es/srv/app/games.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::srv::gog {

// `full` produktu w języku rozwiązywanego opisu; nullopt = 404 albo brak pola; błąd = sieć.
using FullFetch = std::function<GogResult<std::optional<std::string>>(const std::string& product_id)>;

// Klucz z własnym id i obcy `product_feature_N`: usunięte. Obcy `product_description_N`: `full` produktu N,
// rozwiązany tą samą regułą (głębokość ≤ 3, cykl → `cycle`, 404 albo N spoza 6–12 cyfr → `unresolved`, bez
// żądania). Stan `resolved`/`none` przy tekście; bez tekstu po rozwiązaniu stan ustala `GameService`.
[[nodiscard]] GogResult<app::ResolvedText> resolve_description(const std::string& pid, std::string_view html,
                                                               const FullFetch& fetch);

// Grafiki GOG (5b-6): pobranie z `images.gog-statics.com` i dekodowanie wyłącznie przez `es-imgdec`.
struct GogMedia {
    infra::MediaStore* store = nullptr;
    std::function<GogResult<std::string>(const std::string& url)> fetch;
    std::function<infra::MediaResult<infra::ReencodedImage>(std::span<const std::uint8_t>)> decode;
};

class GogLibrary {
public:
    static constexpr std::int64_t kRecheckMs = std::int64_t{7} * 24 * 3600 * 1000;

    GogLibrary(infra::Database& db, GogApi& api, app::GameService& games, std::function<std::int64_t()> now);

    // Istniejąca gra (także usunięta przez administratora) zostaje bez zmian.
    [[nodiscard]] infra::DbResult<domain::Id> ensure_game(const std::string& pid, const std::string& title);
    // Bez wywołania grafiki nie są pobierane (dane gry tak).
    void set_media(GogMedia media) { media_ = std::move(media); }

    // Opisy, dane gry (`game_meta`, rok) i grafiki z `v2/games`. Błędy: z `GogApi` (sieć, logowanie),
    // `internal` (baza). Błąd jednej grafiki nie przerywa pozostałych.
    [[nodiscard]] GogResult<void> refresh(const std::string& pid, domain::Id game_id);
    // `gog_check`: gra w bibliotece i opis GOG starszy niż `kRecheckMs` (albo brak), albo gra bez grafik GOG
    // → `refresh`.
    [[nodiscard]] GogResult<void> refresh_if_stale(const std::string& pid);
    // Synchronizacja (5c-27): grafiki posiadanej gry, której jeszcze nie ma w bibliotece (nie pobrana) —
    // w magazynie grafik od razu (logo w panelu), z grą wiązane przy jej pierwszym pobraniu. Gra w bibliotece
    // albo z grafikami GOG: bez zmian.
    [[nodiscard]] GogResult<void> prefetch_media(const std::string& pid);

private:
    // Angielski i języki kont, w których GOG ma opisy: pary (`locale`, język).
    [[nodiscard]] GogResult<std::vector<std::pair<std::string_view, std::string_view>>> description_locales();
    [[nodiscard]] GogResult<void> refresh_game(const std::string& pid, domain::Id game_id);
    // Grafiki v2; bez logo w v2 — logo produktu (`GogProductInfo::logo`), jak GogGui. Błąd API = bez logo.
    [[nodiscard]] std::vector<std::pair<api::MediaKind, std::string>> images_of(const std::string& pid,
                                                                                const GogGameV2& v);
    // Skrót nowej grafiki, gdy została domyślną (okładka → `games.cover_sha256`); nullopt = bez zmiany.
    [[nodiscard]] std::optional<crypto::Sha256Digest> fetch_image(const std::string& pid,
                                                                  std::optional<domain::Id> game_id,
                                                                  api::MediaKind kind,
                                                                  const std::string& url);

    infra::LibraryStore library_;
    infra::GameStore store_;
    infra::GogStore gog_;
    GogMedia media_;
    GogApi* api_;
    app::GameService* games_;
    std::function<std::int64_t()> now_;
};

}  // namespace es::srv::gog
