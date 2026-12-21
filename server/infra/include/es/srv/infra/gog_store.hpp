#pragma once

// Konto GOG serwera (`gog_account`, jeden wiersz `id = 1`), produkty (`gog_products`) i buildy widziane przy
// sprawdzaniu (`gog_builds_seen`). Tokeny nie są w bazie: `token_secret_ref` to nazwa wpisu w `SecretStore`
// (ADR 0001).

#include "es/api/enums.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

struct GogAccount {
    api::GogAccountState state = api::GogAccountState::disconnected;
    std::optional<std::string> gog_user_id;
    std::optional<std::string> token_secret_ref;
    std::int64_t updated_at = 0;
};

// Produkt z punktu widzenia sprawdzania buildów. `kind`: `game`, `dlc`, `pack`, `other`, `unavailable` (brak
// w API GOG) albo pusty (metadane jeszcze nie pobrane).
struct GogProduct {
    std::string product_id;
    std::string kind;
    bool owned = false;
    std::optional<std::string> current_build_id;
    std::optional<std::string> title;
    std::optional<std::string> slug;             // `^[a-z0-9][a-z0-9_-]{0,120}$` (nazwa folderu extras)
    std::optional<std::string> download_choice;  // `always` (POBIERZ) / `never` (USUŃ Z MAGAZYNU)
};

// Wiersz listy gier GOG w panelu (posiadane gry, bez DLC), stan już wyliczony.
struct GogGameRow {
    std::string product_id;
    std::string title;
    std::optional<std::string> build_id;
    std::optional<std::int64_t> size;
    std::optional<std::int64_t> download_bytes;
    std::optional<std::int64_t> reused_bytes;
    api::GogGameState state = api::GogGameState::not_ingested;
    std::optional<std::string> error;
};

// Build z `content-system…/builds` (tylko Windows).
struct GogBuild {
    std::string build_id;
    int generation = 2;
    std::optional<std::int64_t> date_published;
    std::optional<std::string> branch;
    std::string link;          // adres meta buildu z API (nie w bazie)
    std::string version_name;  // etykieta wydania z API (nie w bazie)
};

// Extras GOG (ADR 0001): wpis z `bonus_content`, klasa i decyzja (`admin_override` = ręczna, zachowywana).
struct GogExtraRow {
    std::string extra_id;
    std::string name;
    std::string type;
    std::uint64_t size = 0;  // z API, zaokrąglony
    api::ExtrasClass cls = api::ExtrasClass::other;
    api::ExtrasDecision decision = api::ExtrasDecision::include;
    bool admin_override = false;
    bool unavailable = false;  // GOG nie wydaje pliku (5c-14)
};

// Pozycja extras z grą (lista w panelu, 5c-12).
struct GogExtraItemRow {
    std::string product_id;
    std::string title;  // tytuł gry; pusty = metadane jeszcze nie pobrane
    GogExtraRow extra;
};

// Pobrany plik extras (migracja 0004) z danymi obiektu pliku.
struct GogExtraFileRow {
    std::string extra_id;
    std::string file_id;
    std::uint64_t api_size = 0;
    std::string name;  // nazwa w `<gog_root>/extras/<pid>/`
    std::int64_t object_id = 0;
    std::vector<std::byte> chunks;  // SHA-256 po 32 bajty
    std::vector<std::byte> sha256;
    std::uint64_t size = 0;
    bool ok = false;  // `file_objects.state = 'ok'`
};

class GogStore {
public:
    explicit GogStore(Database& db) noexcept : db_(&db) {}

    // Brak wiersza = `disconnected`.
    [[nodiscard]] DbResult<GogAccount> account();
    [[nodiscard]] DbResult<void> put(const GogAccount& account);
    // Produkty posiadane (`owned = 1`) i te z pakietem w bibliotece (`current_build_id`).
    [[nodiscard]] DbResult<std::int64_t> products_owned();
    [[nodiscard]] DbResult<std::int64_t> products_ingested();

    // Lista posiadanych z GOG: wymienione → `owned = 1` (nowe dostają wiersz bez metadanych), reszta → 0.
    [[nodiscard]] DbResult<void> set_owned(std::span<const std::string> product_ids);
    // Posiadane bez metadanych (`kind IS NULL`), najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<std::string>> pending_meta(std::size_t limit);
    // Postęp pobierania metadanych: {posiadane z metadanymi, posiadane}.
    [[nodiscard]] DbResult<std::pair<std::int64_t, std::int64_t>> meta_progress();
    // Metadane produktu; DLC gry (już w tabeli) dostają `base_product_id`.
    [[nodiscard]] DbResult<void> set_meta(std::string_view product_id, std::string_view kind,
                                          const std::optional<std::string>& title,
                                          std::span<const std::string> dlc_ids,
                                          const std::optional<std::string>& slug = std::nullopt);
    // Folder extras wybrany przez administratora (5b-5); brak = extras nie są pobierane.
    [[nodiscard]] DbResult<std::optional<std::string>> extras_folder();
    // Lista gier GOG (panel): posiadane `kind = game`, alfabetycznie, najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<GogGameRow>> games(std::size_t limit);

    // Grafiki GOG (5b-6): już zapisana grafika danego rodzaju (adres GOG, `media.id`, `media.sha256`);
    // `has_logo` = gra ma logo (5c-27).
    struct MediaRef {
        std::string url;
        std::int64_t media_id = 0;
        std::vector<std::byte> sha256;
    };
    [[nodiscard]] DbResult<std::optional<MediaRef>> media_ref(std::string_view product_id,
                                                              api::MediaKind kind);
    [[nodiscard]] DbResult<void> set_media_url(std::string_view product_id, api::MediaKind kind,
                                               std::string_view url, std::int64_t media_id);
    [[nodiscard]] DbResult<bool> has_logo(std::string_view product_id);
    [[nodiscard]] DbResult<void> set_extras_folder(const std::optional<std::string>& path, std::int64_t now);
    [[nodiscard]] DbResult<std::optional<GogProduct>> product(std::string_view product_id);
    // Wszystkie produkty z bieżącym slotem (do przeliczenia po zmianie interwału).
    [[nodiscard]] DbResult<std::vector<std::pair<std::string, std::optional<std::int64_t>>>> slots();
    [[nodiscard]] DbResult<void> set_slot(std::string_view product_id, std::int64_t slot,
                                          std::int64_t next_check_at);
    // Posiadane gry z terminem sprawdzenia `≤ now`, najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<std::string>> due_games(std::int64_t now, std::size_t limit);
    [[nodiscard]] DbResult<void> set_next_check(std::string_view product_id, std::int64_t at);
    // Posiadane gry w kolejności tytułów (bez wielkości liter, potem numer).
    [[nodiscard]] DbResult<std::vector<std::string>> owned_games();
    [[nodiscard]] DbResult<void> set_plan(std::string_view product_id, std::int64_t download_bytes,
                                          std::int64_t reused_bytes, std::int64_t total_bytes);
    [[nodiscard]] DbResult<bool> verify_completed();
    // Wynik sprawdzenia: buildy do `gog_builds_seen`; `picked` inny niż `current_build_id` → stan `new`
    // (do pobrania, 5a-4), o ile build nie ma już stanu.
    [[nodiscard]] DbResult<void> record_check(std::string_view product_id, std::span<const GogBuild> builds,
                                              const GogBuild* picked, std::int64_t now,
                                              const std::optional<std::string>& error);
    // 5a-4: najnowszy build Windows gry w stanie `new` (do pobrania); nullopt = brak.
    [[nodiscard]] DbResult<std::optional<std::string>> new_build(std::string_view product_id);
    // Posiadane gry z buildem `new` (wypełnione: product_id, current_build_id, download_choice).
    [[nodiscard]] DbResult<std::vector<GogProduct>> waiting_new();
    // Wybór administratora dla gry; nullopt = według trybu `gog.auto_download`.
    [[nodiscard]] DbResult<void> set_choice(std::string_view product_id,
                                            std::optional<std::string_view> choice);
    // Usunięcie z magazynu: gra bez pobranego buildu (`current_build_id = NULL`, build `ingested` → bez
    // stanu).
    [[nodiscard]] DbResult<void> forget_ingest(std::string_view product_id);
    // Build pobrany: `current_build_id`, stan buildu `ingested`, `last_error` czyszczony.
    [[nodiscard]] DbResult<void> finish_ingest(std::string_view product_id, std::string_view build_id);
    // Naprawa (5b-4a): pobrany build gry wraca do stanu `new`, więc `gog_ingest` pobierze go ponownie (chunki
    // z dysku, brakujące z CDN). false = gra bez pobranego buildu.
    [[nodiscard]] DbResult<bool> reingest(std::string_view product_id);
    // Błąd pobierania widoczny w panelu (`gog_products.last_error`); build zostaje `new`.
    [[nodiscard]] DbResult<void> set_error(std::string_view product_id, std::string_view error);
    // Wszystkie posiadane DLC (`owned = 1`, `kind = dlc`), posortowane; `base_product_id` bywa pakietem
    // sklepu.
    [[nodiscard]] DbResult<std::vector<std::string>> owned_dlcs();

    // Extras produktu po `extra_id`.
    [[nodiscard]] DbResult<std::vector<GogExtraRow>> extras(std::string_view product_id);
    // Lista z GOG zastępuje zapisaną; wpisy z `admin_override` zachowują klasę i decyzję.
    [[nodiscard]] DbResult<void> put_extras(std::string_view product_id, std::span<const GogExtraRow> rows);
    // Extras wszystkich gier: najpierw czekające na decyzję, potem tytuł gry i nazwa (5c-12).
    [[nodiscard]] DbResult<std::vector<GogExtraItemRow>> all_extras(std::size_t limit);
    // Decyzja administratora (`include_admin` / `exclude_admin`, na stałe); false = nie ma takiej pozycji.
    [[nodiscard]] DbResult<bool> set_extra_decision(std::string_view product_id, std::string_view extra_id,
                                                    api::ExtrasDecision decision);
    // GOG nie wydaje pliku pozycji (5c-14): bez ponawiania, aż ręczne pobranie gry wyzeruje znacznik.
    [[nodiscard]] DbResult<void> set_extra_unavailable(std::string_view product_id,
                                                       std::string_view extra_id);
    [[nodiscard]] DbResult<void> clear_extras_unavailable(std::string_view product_id);
    [[nodiscard]] DbResult<std::vector<GogExtraFileRow>> extra_files(std::string_view product_id);
    [[nodiscard]] DbResult<void> put_extra_file(std::string_view product_id, const GogExtraFileRow& row);
    // Usuwa wpisy plików spoza `keep` (pary `extra_id`, `file_id`).
    [[nodiscard]] DbResult<void> keep_extra_files(std::string_view product_id,
                                                  std::span<const std::pair<std::string, std::string>> keep);

    // Ostatnie zakończone (`completed`) odświeżenie biblioteki; najbliższy termin sprawdzenia posiadanej gry.
    [[nodiscard]] DbResult<std::optional<std::int64_t>> last_library_refresh();
    [[nodiscard]] DbResult<std::optional<std::int64_t>> next_check();

private:
    Database* db_;
};

}  // namespace es::srv::infra
