#pragma once
// Panel „Emulatory” (6b-9a, admin-local.yaml `/admin/emulators`): lista potrzebnych emulatorów i rdzeni
// z wersją i stanem, decyzje o wydaniach (ADR 0017) i wycofanie (T-86). Wołać pod `DbLock`.

#include "es/api/dto.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/app/admin.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/job_store.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::emu {

class EmulatorAdmin {
public:
    // `downloads` = katalog pobranych paczek (`emu_check`). Katalog musi żyć dłużej niż obiekt.
    EmulatorAdmin(db::Database& db, infra::ContentStore& store, infra::JobStore& jobs,
                  const EmulatorCatalog& catalog, std::filesystem::path downloads,
                  std::function<std::int64_t()> now)
        : db_(&db),
          store_(&store),
          jobs_(&jobs),
          catalog_(&catalog),
          downloads_(std::move(downloads)),
          now_(std::move(now)) {}

    [[nodiscard]] app::AdminResult<api::AdminEmulatorList> list();
    // `pending_approval` → `approved` i zadanie `emu_ingest`; inny skrót niż widziany → `hash_mismatch`.
    [[nodiscard]] app::AdminResult<void> approve(std::string_view emulator_id, std::int64_t release_id,
                                                 const api::ReleaseApprove& req, std::string_view actor);
    // `pending_approval` → `rejected`, pobrana paczka usunięta.
    [[nodiscard]] app::AdminResult<void> reject(std::string_view emulator_id, std::int64_t release_id,
                                                std::string_view actor);
    // `current` → `rejected`, pakiet od razu niedostępny; wraca poprzednia wersja, a bez niej `conflict`.
    [[nodiscard]] app::AdminResult<void> revoke(std::string_view emulator_id, std::int64_t release_id,
                                                std::string_view actor);
    // Pobranie nowszej wersji rdzenia także wtedy, gdy ma politykę `manual` (FBNeo): zgoda administratora.
    [[nodiscard]] app::AdminResult<void> update_core(std::string_view core, std::string_view actor);

    // Domyślne emulatory systemów (8-31); wybrany, a jeszcze niepobrany, pobiera `emu_check`.
    [[nodiscard]] app::AdminResult<api::SystemEmulatorList> systems();
    [[nodiscard]] app::AdminResult<void> set_default(std::string_view system_id,
                                                     const std::optional<api::EmulatorChoice>& choice,
                                                     std::string_view actor);

    // Skan ROM-ów jednej platformy we wszystkich folderach biblioteki.
    [[nodiscard]] app::AdminResult<void> scan(std::string_view system_id, std::string_view actor);

    // BIOS-y (6b-9b): folder na serwerze i lista potrzebnych plików ze stanem.
    [[nodiscard]] app::AdminResult<api::AdminBios> bios();
    // Zapis folderu (`path` = null → brak) i zadanie `emu_ingest`, które odświeża pakiet `bios:all`.
    [[nodiscard]] app::AdminResult<void> set_bios(const api::GogExtrasFolder& req, std::string_view actor);

private:
    // Zadanie od razu; `resume` = przycisk uruchamiający: także wstrzymane.
    [[nodiscard]] bool queue(api::ServerJobKind kind, std::string_view target, bool resume = false);
    struct Release {
        std::string version;
        std::string state;
        std::string sha256;
        std::int64_t package_version = 0;
    };
    [[nodiscard]] app::AdminResult<Release> find(std::string_view emulator_id, std::int64_t release_id);
    [[nodiscard]] bool set_state(std::int64_t release_id, std::string_view state);
    [[nodiscard]] bool audit(std::string_view actor, std::string_view action, const std::string& detail);

    db::Database* db_;
    infra::ContentStore* store_;
    infra::JobStore* jobs_;
    const EmulatorCatalog* catalog_;
    std::filesystem::path downloads_;
    std::function<std::int64_t()> now_;
};

}  // namespace es::srv::emu
