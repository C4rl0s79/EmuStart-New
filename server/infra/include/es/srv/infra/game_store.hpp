#pragma once

// Szczegóły gry poza listą biblioteki: metadane (`game_meta`), identyfikatory zewnętrzne
// (`game_ext_ids`) i opisy (`descriptions`, `description_choice`), docs/db/server-schema.md „Biblioteka”.
// `text_raw` jest tylko do diagnostyki i nigdy nie trafia do API; do klienta idą wyłącznie zsanityzowane
// bloki (`blocks_json`, T-63).

#include "es/api/dto.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

struct DescriptionRow {
    api::DescriptionSource source = api::DescriptionSource::manual;
    std::string lang;
    std::string text_raw;
    std::string blocks_json;  // `to_json(std::vector<DescriptionBlock>)`
    api::DescriptionRefState ref_state = api::DescriptionRefState::none;
    std::optional<std::string> resolved_from;
    std::optional<domain::UnixMs> fetched_at;
    std::optional<domain::UnixMs> checked_at;
};

class GameStore {
public:
    explicit GameStore(Database& db) noexcept : db_(&db) {}

    // `discs` nie ma kolumny w `game_meta` (liczba dysków pochodzi z wariantów ROM-ów, Etap 4) i jest
    // pomijane.
    [[nodiscard]] DbResult<void> save_meta(domain::Id game_id, const api::GameMeta& meta);
    [[nodiscard]] DbResult<std::optional<api::GameMeta>> meta(domain::Id game_id);

    // `source` = `GameSource` (gog, steam); jeden identyfikator źródła na grę.
    [[nodiscard]] DbResult<void> save_ext_id(domain::Id game_id, api::GameSource source,
                                             std::string_view ext_id);
    [[nodiscard]] DbResult<std::vector<std::pair<api::GameSource, std::string>>> ext_ids(domain::Id game_id);
    // Gra o identyfikatorze źródła (także usunięta); nullopt = brak.
    [[nodiscard]] DbResult<std::optional<domain::Id>> game_by_ext_id(api::GameSource source,
                                                                     std::string_view ext_id);

    [[nodiscard]] DbResult<void> save_description(domain::Id game_id, const DescriptionRow& row);
    [[nodiscard]] DbResult<std::vector<DescriptionRow>> descriptions(domain::Id game_id);
    // Języki wszystkich kont (`user_prefs`), bez powtórzeń.
    [[nodiscard]] DbResult<std::vector<std::string>> account_languages();
    // `nullopt` = wybór automatyczny.
    [[nodiscard]] DbResult<void> set_description_choice(domain::Id game_id,
                                                        std::optional<api::DescriptionSource> source);
    [[nodiscard]] DbResult<std::optional<api::DescriptionSource>> description_choice(domain::Id game_id);

private:
    Database* db_;
};

}  // namespace es::srv::infra
