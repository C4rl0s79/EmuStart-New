#pragma once

// Lista gier GOG i harmonogram sprawdzania buildów (ADR 0001 „Zakres i harmonogram”, ARCHITECTURE §6.4,
// T-51):
// - `gog_library_refresh` (co `gog.library_refresh_interval` godzin): posiadane produkty, metadane nowych
//   paczkami (wznawialnie: produkt bez `kind` to praca do zrobienia), grafiki gier jeszcze niepobranych
//   (5c-27, paczkami od `media_after`), sloty;
// - `gog_check` (jedno zadanie na grę, `target = pid`): buildy Windows do `gog_builds_seen`, nowy wybrany
//   build dostaje stan `new` i, gdy jest magazyn GOG, zadanie `gog_ingest` (5a-4);
// - slot gry: `SHA-256(pid) mod okres` w minutach, okres = `gog.check_interval` dni z twardym minimum
//   w kodzie; takt kolejkuje gry z terminem i od razu przesuwa termin o okres (błąd sprawdzenia nie zapętla).
// Tempo żądań ogranicza klient HTTPS (1 s na host), więc ręczne `/admin/gog/sync` go nie obchodzi.
// Wątki: wszystko pod `db_mutex` (pętla zadań, panel); sieć tylko przez `GogApi` z blokadą zwolnioną.

#include "es/api/dto.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/job_store.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::gog {

class GogLibrary;

class GogSync {
public:
    static constexpr std::int64_t kMinCheckIntervalDays = 1;     // T-51: niezależnie od ustawień
    static constexpr std::int64_t kMinLibraryIntervalHours = 1;  // T-51
    static constexpr std::int64_t kTickMs = 60'000;
    static constexpr std::size_t kWorkers = 8;         // równoległe zapytania synchronizacji (GogGui, 5d-1)
    static constexpr std::size_t kMetaBatch = 64;      // metadane na jedną paczkę zadania
    static constexpr std::size_t kPlanBatch = 32;      // gry na jedną paczkę buildów i planu (5d-1)
    static constexpr std::size_t kMediaBatch = 32;     // gry na jedną paczkę grafik (5c-27)
    static constexpr std::size_t kMaxSyncJobs = 1000;  // `JobsCreated.job_ids` maxItems
    static constexpr std::size_t kDueBatch = 1000;

    GogSync(infra::Database& db, GogAuth& auth, GogApi& api, infra::JobStore& jobs,
            std::function<std::int64_t()> now);

    [[nodiscard]] app::JobStep library_refresh(app::JobContext& ctx);
    [[nodiscard]] app::JobStep library_plan(app::JobContext& ctx);
    [[nodiscard]] app::JobStep library_media(app::JobContext& ctx);
    [[nodiscard]] app::JobStep library_done(app::JobContext& ctx);
    [[nodiscard]] app::JobStep check(app::JobContext& ctx);
    // Sprawdzenie jednej gry (buildy, plan, kolejka pobrania); `job_id` = zadanie `gog_check` (jego
    // intencja), brak = synchronizacja (jak sprawdzenie okresowe).
    [[nodiscard]] app::JobStep check_game(const std::string& pid, std::int64_t now,
                                          std::optional<std::int64_t> job_id);
    // 5a-4: `gog_check` kolejkuje `gog_ingest` dla buildu `new`, gdy `ready()` (magazyn GOG istnieje).
    void set_ingest_ready(std::function<bool()> ready) { ingest_ready_ = std::move(ready); }
    // 5c-1c: zakłada magazyn GOG przy ręcznym POBIERZ (`GogIngest::prepare_store`).
    void set_prepare_store(std::function<bool()> prepare) { prepare_store_ = std::move(prepare); }
    [[nodiscard]] bool ingest_ready() const { return ingest_ready_ && ingest_ready_(); }
    // 5a-9: `gog_check` odświeża opisy gry w bibliotece starsze niż 7 dni.
    void set_library(GogLibrary* library) noexcept { library_ = library; }
    // Transport CDN (`*.gog.com`, `gog-cdn.gcdn.co`) do równoległego pobierania manifestów planu.
    void set_cdn_transport(GogTransport cdn) { cdn_transport_ = std::move(cdn); }
    // Zamykanie serwera przerywa zapytania: przerwana paczka nie przesuwa punktu kontrolnego.
    void set_stopping(std::function<bool()> stopping) { stopping_ = std::move(stopping); }
    // Katalog magazynu GOG (do rozpoznania przejętych plików chunków przed ich publikacją w `chunk_md5c`).
    void set_gog_root(std::function<std::optional<std::filesystem::path>()> root) {
        gog_root_ = std::move(root);
    }

    // Wołany z pętli zadań dowolnie często; pracuje najwyżej raz na `kTickMs` i tylko przy koncie
    // `connected`.
    [[nodiscard]] infra::DbResult<void> tick(std::int64_t now);

    // `POST /admin/gog/sync`. Konto nie `connected` → gog_auth_required; produkt spoza posiadanych gier →
    // validation_failed; więcej niż `kMaxSyncJobs` gier → limit_exceeded.
    [[nodiscard]] GogResult<api::JobsCreated> sync(const api::GogSyncRequest& req);
    // `DELETE /admin/gog/account`: odłączenie i anulowanie zadań GOG w kolejce.
    [[nodiscard]] GogResult<void> disconnect(std::string_view actor);

    // Po zmianie `gog.auto_download`: kolejkuje `gog_ingest` gier czekających z nowym buildem, które według
    // nowego trybu powinny się pobrać (jednorazowo; bez magazynu GOG nic).
    [[nodiscard]] infra::DbResult<void> apply_auto_download();
    // Jedna reguła pobierania (`gog_check` i `apply_auto_download`): tryb 0 („nic”) wyłącza każde pobieranie
    // automatyczne (5d-3), także gier z wyborem `always`; poza tym wybór administratora dla gry (`always` /
    // `never`) przed trybem `gog.auto_download`. Ręczne POBIERZ idzie inną drogą (`kDownloadCheckPriority`).
    [[nodiscard]] static bool auto_ingest(int mode, bool downloaded,
                                          const std::optional<std::string>& choice = std::nullopt) noexcept {
        if (mode <= 0) {
            return false;
        }
        if (choice) {
            return *choice == "always";
        }
        return mode >= 2 || (mode == 1 && downloaded);
    }

    // Akcje na pojedynczej grze z panelu (`POST /admin/gog/games/{id}/{action}`). Gra spoza posiadanych →
    // not_found; brak magazynu GOG → conflict; konto nie `connected` → gog_auth_required (poza `remove`).
    enum class GameAction { download, check, repair, remove };
    void set_content(infra::ContentStore* content) noexcept { content_ = content; }
    [[nodiscard]] GogResult<api::JobsCreated> game_action(std::string_view product_id, GameAction action);

    // Slot w minutach okresu i najbliższy termin slotu `≥ from`.
    [[nodiscard]] static std::int64_t slot_of(std::string_view product_id, std::int64_t days);
    [[nodiscard]] static std::int64_t slot_time(std::int64_t slot, std::int64_t days, std::int64_t from);

private:
    [[nodiscard]] infra::DbResult<std::int64_t> interval_days();
    [[nodiscard]] infra::DbResult<void> reslot(std::int64_t days, std::int64_t now);
    [[nodiscard]] bool connected();
    [[nodiscard]] bool stopping() const { return stopping_ && stopping_(); }
    [[nodiscard]] infra::DbResult<int> auto_mode();

    infra::Database* db_;
    infra::GogStore store_;
    GogAuth* auth_;
    GogApi* api_;
    infra::JobStore* jobs_;
    std::function<std::int64_t()> now_;
    std::optional<std::int64_t> last_tick_;
    std::optional<std::int64_t> slotted_days_;  // okres, dla którego sloty są aktualne
    std::function<bool()> ingest_ready_;
    std::function<bool()> prepare_store_;
    std::function<bool()> stopping_;
    GogLibrary* library_ = nullptr;
    GogTransport cdn_transport_;
    std::function<std::optional<std::filesystem::path>()> gog_root_;
    infra::ContentStore* content_ = nullptr;
};

}  // namespace es::srv::gog
