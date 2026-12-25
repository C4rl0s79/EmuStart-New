#pragma once

// Repozytorium biblioteki: `games` i `change_log` (docs/db/server-schema.md „Biblioteka”, C-8). Każda zmiana
// gry i jej wpis w dzienniku powstają w jednej transakcji: stary wiersz `(entity, entity_id)` znika, nowy
// dostaje kolejny `rev` z AUTOINCREMENT, a `games.rev` przyjmuje ten sam numer. Dziennik ma więc najwyżej
// jeden wiersz na grę, a `since` kosztuje O(zmienione). Tylko zapytania z parametrami (R3-17).

#include "es/srv/domain/library.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace es::srv::infra {

// Wpis dziennika z bieżącym stanem gry; `game` puste = gra usunięta (tombstone) albo jej brak.
struct ChangeRow {
    std::int64_t rev = 0;
    domain::Id id = 0;
    std::string key;  // klucz gry; pusty = gra bez numeru platformy (pomijana w odpowiedziach)
    std::optional<domain::Game> game;
};

class LibraryStore {
public:
    explicit LibraryStore(Database& db) noexcept : db_(&db) {}

    // Zapis gry: `id == 0` tworzy nową, inaczej zastępuje istniejącą (także przywraca usuniętą). Zwraca grę
    // z nadanym `id` i `rev`. Nieistniejące `id` → `constraint`.
    // `ext_id`: numer platformy gry (`game_ext_ids` dla `game.source`) zapisany w tej samej transakcji co
    // wpis dziennika — delta nigdy nie widzi gry bez klucza (5c-29).
    [[nodiscard]] DbResult<domain::Game> save_game(domain::Game game,
                                                   std::optional<std::string_view> ext_id = std::nullopt);
    // Tombstone: `deleted = 1` i wpis `delete` w dzienniku. false = brak gry albo już usunięta.
    [[nodiscard]] DbResult<bool> delete_game(domain::Id id);
    // Wpis dziennika dla gry zapisanej poza `save_game` (skan ROM-ów), w transakcji wywołującego.
    [[nodiscard]] DbResult<void> log_game(domain::Id id, bool deleted);
    // Zmieniły się dane gry widoczne na liście: wpis dla niej albo dla gry, której jest wydaniem; usunięta =
    // nic.
    [[nodiscard]] DbResult<void> touch_game(domain::Id id);
    [[nodiscard]] DbResult<std::optional<domain::Game>> find_game(domain::Id id);

    // Największy `rev` w dzienniku (0 dla pustej biblioteki).
    [[nodiscard]] DbResult<std::int64_t> server_rev();
    // `settings['library.min_rev']`: najmniejszy `since`, dla którego dziennik jest kompletny (C-8).
    [[nodiscard]] DbResult<std::int64_t> min_rev();

    // Gry nieusunięte o `id > after_id`, rosnąco po `id`, najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<domain::Game>> snapshot(domain::Id after_id, std::size_t limit);
    // Wpisy dziennika o `rev > after_rev`, rosnąco po `rev`, najwyżej `limit`.
    [[nodiscard]] DbResult<std::vector<ChangeRow>> changes_since(std::int64_t after_rev, std::size_t limit);
    // Wydania dołączone do innych gier (8-11), od `id > after_id`; `rev` = ostatnie `id`.
    [[nodiscard]] DbResult<api::ReleasePage> releases(domain::Id after_id, std::size_t limit);

private:
    Database* db_;
};

}  // namespace es::srv::infra
