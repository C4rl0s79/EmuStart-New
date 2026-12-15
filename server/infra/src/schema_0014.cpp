// Migracja 0014 (5c-22): manifesty jednostek opisywały chunk według źródła (wycinek SFC `none`), choć magazyn
// trzymał tę samą treść jako `zlib`; klient odrzucał chunk (`size_mismatch`). Aktualny build każdej pobranej
// gry wraca do stanu `new` (jak `GogStore::reingest`): następne sprawdzenie przebuduje manifesty, chunki już
// są.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0014_script() {
    return "UPDATE gog_builds_seen SET state = 'new' WHERE os = 'windows' AND state = 'ingested' AND "
           "build_id = "
           "(SELECT current_build_id FROM gog_products p WHERE p.product_id = gog_builds_seen.product_id);";
}

}  // namespace es::srv::infra
