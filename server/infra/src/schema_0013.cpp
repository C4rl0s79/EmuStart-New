// Migracja 0013 (5c-19): opisy GOG do ponownego pobrania. Sanityzator 5c-17 (`<br>` = nowa linia) zmienia
// bloki, a zapisane opisy były przeliczane dopiero po wygaśnięciu; wyzerowany `checked_at` = pobranie przy
// najbliższym sprawdzeniu gry.

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0013_script() {
    return "UPDATE descriptions SET checked_at = NULL WHERE source = 'gog';";
}

}  // namespace es::srv::infra
