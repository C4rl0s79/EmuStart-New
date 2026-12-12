// Migracja 0010: wybór administratora dla pojedynczej gry GOG (POBIERZ = always, USUŃ Z MAGAZYNU = never).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0010_script() {
    return R"sql(
ALTER TABLE gog_products ADD COLUMN download_choice TEXT CHECK(download_choice IN ('always', 'never'));
)sql";
}

}  // namespace es::srv::infra
