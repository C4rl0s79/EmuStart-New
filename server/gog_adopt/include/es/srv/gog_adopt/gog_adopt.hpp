#pragma once

// Przejęcie archiwum GogGui (ADR 0016): `POST/GET /admin/gog/adopt` i zadanie `gog_adopt`, fazy `checked` →
// `marked` → `moving` → `moved` (5b-2) → `cleaned` → `indexing` → `done` (5b-3). Faza trafia do
// `gog_adoption.phase` przed krokiem, więc po awarii zadanie wznawia się od niej. Gry z archiwum trafiają do
// biblioteki zwykłym `gog_check` → `gog_ingest`, który czyta chunki z magazynu (rewizja ADR 0016,
// 2026-12-10).

#include "es/api/dto.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/gog_adoption.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_root_store.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::gog_adopt {

struct AdoptConfig {
    std::filesystem::path target;  // `<server_data>\store\gog`
    std::string server_id;
    std::wstring goggui_exe = L"GOGManager.exe";  // nazwa programu GogGui po kompilacji
};

class GogAdopt {
public:
    static constexpr std::string_view kInUse = "zamknij programy korzystające z archiwum i ponów przejęcie";
    static constexpr std::string_view kNoGog =
        "połącz konto GOG i zsynchronizuj listę gier, potem ponów przejęcie";

    GogAdopt(infra::Database& db, infra::JobStore& jobs, AdoptConfig config,
             std::function<std::int64_t()> now);

    // Korzeń spoza listy → not_found; nie `gog` → validation_failed; przejęcie trwa albo skończone, cel
    // istnieje, inny wolumin, działa GogGui → conflict; obcy `archive.json` → unsupported_format. Po `failed`
    // ponowienie od zapisanej fazy.
    [[nodiscard]] gog::GogResult<api::GogAdoptStatus> start(const api::GogAdoptRequest& req,
                                                            std::string_view actor);
    // Brak przejęcia → not_found.
    [[nodiscard]] gog::GogResult<api::GogAdoptStatus> status();
    [[nodiscard]] app::JobStep step(app::JobContext& ctx);

    // Po fazie `moved`: `<cel>/es-server.lock` otwarty na wyłączność do końca życia obiektu. Przy starcie
    // serwera. false = przejęcie przeniesione, a blokady nie da się wziąć.
    [[nodiscard]] bool lock_store();
    // `gog_ingest` dopiero bez przejęcia albo po `done`: chunki przeniesionego archiwum nie są jeszcze w
    // indeksie.
    [[nodiscard]] bool ingest_allowed();

private:
    // Warunki fazy `checked`; pusty = spełnione, inaczej kod i komunikat dla panelu.
    struct Refusal {
        api::ErrorCode code = api::ErrorCode::conflict;
        std::string message;
    };
    [[nodiscard]] std::optional<Refusal> check(const std::filesystem::path& source);
    [[nodiscard]] bool write_marker(const std::filesystem::path& source);
    // `cleaned`: `*.tmp`, `*.gogpart` w magazynie (bez `exchange/`), bez `db_mutex`.
    [[nodiscard]] bool cleanup();
    // `indexing`: rekordy archiwum → `adopt_records`, `gog_check` dla posiadanych gier; komunikat = odmowa.
    [[nodiscard]] std::optional<std::string> index(std::int64_t now);
    [[nodiscard]] app::JobStep fail(std::string message);

    infra::GogAdoptionStore store_;
    infra::LibraryRootStore roots_;
    infra::AuditStore audit_;
    infra::GogStore gog_;
    infra::JobStore* jobs_;
    AdoptConfig config_;
    std::function<std::int64_t()> now_;
    std::optional<infra::ExclusiveLock> lock_;
};

}  // namespace es::srv::gog_adopt
