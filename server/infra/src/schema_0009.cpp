// Migracja 0009 (5b-6): adresy grafik GOG już zapisanych w magazynie grafik. Nazwy plików GOG są skrótami
// treści, więc ten sam adres oznacza tę samą grafikę i nie jest pobierany ponownie.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0009_script() {
    return R"sql(
CREATE TABLE gog_media(
    product_id TEXT NOT NULL,
    kind TEXT NOT NULL,
    url TEXT NOT NULL CHECK(length(url) <= 4096),
    media_id INTEGER NOT NULL REFERENCES media(id),
    PRIMARY KEY(product_id, kind)
) WITHOUT ROWID;
)sql";
}

}  // namespace es::srv::infra
