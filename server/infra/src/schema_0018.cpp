// Migracja 0018 (5d-10): plan aktualizacji gier już pobranych — po pobraniu plan nie był zerowany, więc
// „Do pobrania” pokazywało rozmiar sprzed pobrania. Gra z pobranym bieżącym buildem: 0 do pobrania, całość
// ponownie użyta (jak po `GogStore::finish_ingest`).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0018_script() {
    return "UPDATE gog_products SET plan_download_bytes = 0, "
           "plan_reused_bytes = COALESCE(plan_total_bytes, plan_reused_bytes) "
           "WHERE plan_download_bytes IS NOT NULL AND EXISTS (SELECT 1 FROM gog_builds_seen b "
           "WHERE b.product_id = gog_products.product_id AND b.os = 'windows' "
           "AND b.build_id = gog_products.current_build_id AND b.state = 'ingested');\n";
}

}  // namespace es::srv::infra
