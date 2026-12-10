// Migracja 0008 (5b-5): slug gry GOG (nazwa folderu extras) i folder extras wybrany przez administratora.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0008_script() {
    return R"sql(
ALTER TABLE gog_products ADD COLUMN slug TEXT CHECK(slug IS NULL OR length(slug) <= 121);
CREATE TABLE gog_extras_folder(
    id INTEGER PRIMARY KEY CHECK(id = 1),
    path TEXT NOT NULL,
    set_at INTEGER NOT NULL
);
)sql";
}

}  // namespace es::srv::infra
