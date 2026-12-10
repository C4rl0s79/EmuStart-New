// Migracja 0006 (Etap 5b-4b, ADR 0016 „Kontener małych plików”): licznik mikrochunków GogGui usuniętych przy
// przeglądzie magazynu GOG (treść jest w kontenerze SFC).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0006_script() {
    return R"sql(
ALTER TABLE gog_verify_state ADD COLUMN micro_deleted INTEGER NOT NULL DEFAULT 0;
ALTER TABLE gog_verify_state ADD COLUMN micro_bytes INTEGER NOT NULL DEFAULT 0;
)sql";
}

}  // namespace es::srv::infra
