// Migracja 0015: zapis planu aktualizacji gry GOG (`plan_download_bytes`, `plan_reused_bytes`,
// `plan_total_bytes`) wyliczanego z manifestu buildu podczas `gog_check`.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0015_script() {
    return "ALTER TABLE gog_products ADD COLUMN plan_download_bytes INTEGER;\n"
           "ALTER TABLE gog_products ADD COLUMN plan_reused_bytes INTEGER;\n"
           "ALTER TABLE gog_products ADD COLUMN plan_total_bytes INTEGER;\n";
}

}  // namespace es::srv::infra
