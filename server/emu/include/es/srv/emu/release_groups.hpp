#pragma once
// Wydania jednej gry pod różnymi tytułami (8-20): o tym, co jest tą samą grą, decyduje `releases.json`.
// Zmienia się tylko `games.main_id`; dane graczy i klucze gier zostają, więc korekta listy rozdziela gry
// sama.

#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/infra/library_store.hpp"

namespace es::srv::emu {

// Liczy grupy od nowa i zapisuje różnice w dzienniku zmian; `false` = błąd bazy. Transakcję daje wołający.
[[nodiscard]] bool group_releases(db::Database& db, infra::LibraryStore& library,
                                  const SystemsCatalog& systems);

}  // namespace es::srv::emu
