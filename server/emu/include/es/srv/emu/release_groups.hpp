#pragma once
// Wydania jednej gry pod różnymi tytułami (8-20, 8-75). Łączy je `releases.json` i pozycja w bazie LaunchBox,
// automaty z MAME i FBNeo ten sam zestaw główny (8-76), a poprawka administratora ma pierwszeństwo. Zmienia
// się tylko `games.main_id`; dane graczy i klucze gier zostają, więc korekta rozdziela gry sama.

#include "es/api/dto.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/infra/library_store.hpp"

#include <cstdint>
#include <expected>
#include <string_view>

namespace es::srv::emu {

// Liczy grupy od nowa i zapisuje różnice w dzienniku zmian; `false` = błąd bazy. Transakcję daje wołający.
[[nodiscard]] bool group_releases(db::Database& db, infra::LibraryStore& library,
                                  const SystemsCatalog& systems);

// Miejsce wydania wskazane przez administratora, dla wszystkich graczy. Brak gry = `not_found`, gra docelowa
// z innego systemu albo ta sama = `validation_failed`.
[[nodiscard]] std::expected<void, api::ErrorCode> set_release_fix(
    db::Database& db, infra::LibraryStore& library, const SystemsCatalog& systems, std::string_view game_key,
    const api::ReleaseFix& fix, std::string_view actor, std::int64_t now_ms);

}  // namespace es::srv::emu
