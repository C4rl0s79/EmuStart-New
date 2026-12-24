#pragma once

// Odczyty z API GOG potrzebne do listy gier i sprawdzania buildów (ARCHITECTURE §6.4 pkt 1–2). Token dostępu
// tylko w nagłówku `Authorization`, nigdy w adresie; żądania idą z `db_mutex` zwolnionym
// (`DbLock::unlocked`), wywołujący trzyma blokadę. 401 → jedno wymuszone odświeżenie tokenu i powtórka; drugi
// 401 → konto `auth_required` (zdarzenie dla panelu).

#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/infra/gog_store.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::gog {

struct GogProductInfo {
    std::string kind;  // `game`, `dlc`, `pack` albo `other`
    std::optional<std::string> title;
    std::vector<std::string> dlc_ids;
    std::optional<std::string> slug;  // tylko bezpieczna nazwa folderu (`safe_slug`)
    std::optional<std::string>
        logo;  // `images.logo2x` (inaczej `logo`) jako `https://images.gog-statics.com/…`
};

// Slug GOG jako nazwa folderu: `^[a-z0-9][a-z0-9_-]{0,120}$` (reguła GogGui) i bez nazw zarezerwowanych
// Windows.
[[nodiscard]] bool safe_slug(std::string_view s) noexcept;

// Grafiki i dane gry z `api.gog.com/v2/games/<id>` (5b-6). Adres grafiki tylko
// `https://images.gog-statics.com/<nazwa>.(jpg|png|webp)`; pola niezgodne z regułami pomijane.
struct GogGameV2 {
    std::vector<std::pair<api::MediaKind, std::string>> images;  // cover, background, logo, icon
    std::optional<std::string> developer;
    std::optional<std::string> publisher;
    std::vector<std::string> genres;          // tagi GOG, ≤ 16, każdy ≤ 64 bajty, bez powtórzeń
    std::optional<std::string> release_date;  // RRRR-MM-DD
};

[[nodiscard]] bool gog_image_url(std::string_view url) noexcept;

// Plik extras (`downloads.bonus_content[].files[]`); `downlink` = adres
// `api.gog.com/products/{pid}/downlink/…`.
struct GogExtraFile {
    std::string id;
    std::uint64_t size = 0;
    std::string downlink;
};

struct GogExtra {
    std::string id;
    std::string name;
    std::string type;  // np. `manuals`, `audio`, `game add-ons`
    std::uint64_t size = 0;
    std::vector<GogExtraFile> files;
};

// Odpowiedź `downlink`: adres pliku na CDN (z podpisem: nie logować) i adres XML z MD5 (opcjonalny).
struct GogDownlink {
    std::string url;
    std::optional<std::string> checksum;
};

// Opis produktu: HTML z GOG przed sanityzacją (ADR 0012); treści nie logować.
struct GogDescription {
    std::optional<std::string> lead;
    std::optional<std::string> full;
    std::optional<std::string> whats_cool;
};

// Języki, na które GOG naprawdę tłumaczy opisy (sprawdzone 2026-12-24); w innych oddaje tekst angielski.
inline constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kDescriptionLocales{
    {{"en-US", "en"}, {"pl-PL", "pl"}, {"de-DE", "de"}, {"fr-FR", "fr"}, {"ru-RU", "ru"}, {"zh-Hans", "zh"}}};

// Błędy: gog_auth_required; upstream_unavailable (sieć, 5xx, inny status); unsupported_format (odpowiedź
// 200, ale niezrozumiała albo za duża).
class GogApi {
public:
    static constexpr std::size_t kMaxResponse = std::size_t{4} << 20U;
    static constexpr std::size_t kMaxOwned = 100'000;
    static constexpr std::size_t kMaxBuilds = 1000;
    static constexpr std::size_t kMaxDlcs = 1000;
    static constexpr std::size_t kMaxCdnUrls = 16;
    static constexpr std::size_t kMaxExtras = 1000;

    GogApi(GogAuth& auth, GogTransport transport) : auth_(&auth), transport_(std::move(transport)) {}

    // `embed.gog.com/user/data/games`: identyfikatory posiadanych produktów.
    [[nodiscard]] GogResult<std::vector<std::string>> owned();
    // `api.gog.com/products/{pid}`; nullopt = 404 (produktu nie ma w API: paczka goodies, wycofany).
    [[nodiscard]] GogResult<std::optional<GogProductInfo>> product(std::string_view product_id);
    // `api.gog.com/products/{pid}?expand=downloads`: extras (`bonus_content`); 404 → pusta lista.
    [[nodiscard]] GogResult<std::vector<GogExtra>> extras(std::string_view product_id);
    // Extras gry i jej posiadanych DLC (`owned_dlcs` posortowane; `expanded_dlcs` gry), np. ścieżki dźwiękowe
    // sprzedawane jako DLC (5c-11). Jedna reguła dla synchronizacji i pobierania.
    [[nodiscard]] GogResult<std::vector<GogExtra>> extras_with_dlcs(
        std::string_view product_id, const std::vector<std::string>& owned_dlcs);
    // `api.gog.com/products/{pid}?expand=description&locale=…` (`kDescriptionLocales`); nullopt = 404.
    [[nodiscard]] GogResult<std::optional<GogDescription>> description(std::string_view product_id,
                                                                       std::string_view locale);
    // `api.gog.com/v2/games/{pid}?locale=…`: pole `description` (krok 2 ADR 0012); nullopt = 404 albo brak.
    [[nodiscard]] GogResult<std::optional<std::string>> description_v2(std::string_view product_id,
                                                                       std::string_view locale);
    // Grafiki i dane gry (`v2/games`, `en-US`); nullopt = 404.
    [[nodiscard]] GogResult<std::optional<GogGameV2>> game_v2(std::string_view product_id);
    // `downlink` pliku extras (tylko `https://api.gog.com/products/…/downlink/…`) → adres CDN i XML sumy.
    [[nodiscard]] GogResult<GogDownlink> downlink(const std::string& url);
    // `content-system.gog.com/products/{pid}/os/windows/builds?generation=2` (zwraca też buildy v1); 404 =
    // brak.
    [[nodiscard]] GogResult<std::vector<infra::GogBuild>> builds(std::string_view product_id);

    // `content-system.gog.com/products/{pid}/secure_link`: adresy bazowe CDN chunków (tylko `https`, najpierw
    // fastly; koncepcja `_secure_endpoint` GogGui). Adres zawiera podpis dostępu: nie logować.
    [[nodiscard]] GogResult<std::vector<std::string>> secure_link(std::string_view product_id);
    // Build v1: adresy pliku `<timestamp>/<tail>` (`main.bin` albo `<gameID>/main.bin`) produktu
    // `product_id`.
    [[nodiscard]] GogResult<std::vector<std::string>> secure_link_v1(std::string_view product_id,
                                                                     std::string_view timestamp,
                                                                     std::string_view tail);

    // `content-system.gog.com/dependencies/repository?generation=2` → adres manifestu repozytorium zależności
    // (`https`, ścieżka `…/content-system/v2/dependencies/meta/`).
    [[nodiscard]] GogResult<std::string> dependency_repository();
    // `open_link …/dependencies/store/`: adresy bazowe chunków zależności (bez podpisu konta).
    [[nodiscard]] GogResult<std::vector<std::string>> dependency_links();

    // Wybór buildu (koncepcja `_pick_build` GogGui): pierwszy bez gałęzi, inaczej pierwszy; nullptr = brak.
    [[nodiscard]] static const infra::GogBuild* pick(std::span<const infra::GogBuild> builds) noexcept;
    [[nodiscard]] GogResult<net::Response> get(const std::string& url);

private:
    [[nodiscard]] GogResult<std::vector<std::string>> links(std::string_view product_id,
                                                            std::string_view query, std::string_view tail);
    [[nodiscard]] GogResult<std::vector<std::string>> endpoints(const std::string& url,
                                                                std::string_view tail);

    GogAuth* auth_;
    GogTransport transport_;
};

}  // namespace es::srv::gog
