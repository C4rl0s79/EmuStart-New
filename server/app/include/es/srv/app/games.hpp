#pragma once

// Szczegóły gry (`GET /games/{id}`) i zapis opisów (ADR 0012). Każdy opis przechodzi przez sanityzator przy
// zapisie; do klienta trafiają wyłącznie bloki. Opis z nierozwiązanym odwołaniem („Product Description NNNN”)
// nie jest pokazywany: wybór przechodzi do następnego źródła w kolejności.

#include "es/api/dto.hpp"
#include "es/srv/domain/description.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::app {

struct GameConfig {
    // Preferowane języki opisu w kolejności; brak trafienia → pierwszy dostępny.
    std::vector<std::string> description_langs{"pl", "en"};
};

struct SavedDescription {
    api::DescriptionRefState ref_state = api::DescriptionRefState::none;
    std::optional<domain::DescriptionRef> ref;  // do rozwiązania przez GOG (etap 5a)
};

class GameService {
public:
    GameService(infra::LibraryStore& library, infra::GameStore& games, infra::MediaStore& media,
                GameConfig config, std::function<domain::UnixMs()> now);

    // Błędy: `not_found` (brak gry), `validation_failed` (zły tag języka), `internal` (baza).
    [[nodiscard]] std::expected<SavedDescription, api::ErrorCode> save_description(
        domain::Id game_id, api::DescriptionSource source, std::string_view lang, std::string_view raw);

    // `nullopt` = brak gry albo gra usunięta.
    [[nodiscard]] std::expected<std::optional<api::GameDetails>, api::ErrorCode> details(domain::Id game_id);

private:
    [[nodiscard]] std::optional<api::GameDescription> pick_description(
        const std::vector<infra::DescriptionRow>& rows, std::optional<api::DescriptionSource> choice) const;

    infra::LibraryStore* library_;
    infra::GameStore* games_;
    infra::MediaStore* media_;
    GameConfig config_;
    std::function<domain::UnixMs()> now_;
};

}  // namespace es::srv::app
