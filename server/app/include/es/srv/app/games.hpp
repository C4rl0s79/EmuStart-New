#pragma once

// Szczegóły gry (`GET /games/{id}`) i zapis opisów (ADR 0012). Każdy opis przechodzi przez sanityzator przy
// zapisie; do klienta trafiają wyłącznie bloki. Opis z nierozwiązanym kluczem GOG (`product_description_N`)
// albo bez tekstu po rozwiązaniu nie jest pokazywany: wybór przechodzi do następnego źródła w kolejności.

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
    // Języki opisu, gdy brak go w językach gracza; brak trafienia → pierwszy dostępny.
    std::vector<std::string> description_langs{"en"};
};

struct SavedDescription {
    api::DescriptionRefState ref_state = api::DescriptionRefState::none;
    std::optional<domain::DescriptionRef> ref;  // klucz bez rozwiązania (zapis bez `ResolvedText`)
};

// Treść po rozwiązaniu kluczy przez źródło (GOG, ADR 0012); `raw` zostaje w `text_raw` do diagnostyki.
struct ResolvedText {
    std::string text;
    api::DescriptionRefState ref_state = api::DescriptionRefState::none;
    std::optional<std::string> resolved_from;  // łańcuch id produktów
};

class GameService {
public:
    GameService(infra::LibraryStore& library, infra::GameStore& games, infra::MediaStore& media,
                GameConfig config, std::function<domain::UnixMs()> now);

    // Błędy: `not_found` (brak gry), `validation_failed` (zły tag języka), `internal` (baza).
    // Bez `resolved` blok-klucz oznacza `unresolved`; z `resolved` bloki powstają z `resolved->text`, a brak
    // tekstu w `none`/`resolved` daje `unresolved`.
    [[nodiscard]] std::expected<SavedDescription, api::ErrorCode> save_description(
        domain::Id game_id, api::DescriptionSource source, std::string_view lang, std::string_view raw,
        const ResolvedText* resolved = nullptr);

    // `nullopt` = brak gry albo gra usunięta. `languages`: języki gracza, od najważniejszego (opis).
    [[nodiscard]] std::expected<std::optional<api::GameDetails>, api::ErrorCode> details(
        domain::Id game_id, const std::vector<std::string>& languages = {});
    // Klucz gry z trasy (5c-29) → `details`; `validation_failed` = niepoprawny klucz, nullopt = brak gry.
    [[nodiscard]] std::expected<std::optional<api::GameDetails>, api::ErrorCode> details(
        std::string_view key, const std::vector<std::string>& languages = {});
    // Klucz gry → numer wewnętrzny; nullopt = brak gry. Jedno miejsce tłumaczenia dla tras klienta.
    [[nodiscard]] std::expected<std::optional<domain::Id>, api::ErrorCode> resolve(std::string_view key);

private:
    [[nodiscard]] std::optional<api::GameDescription> pick_description(
        const std::vector<infra::DescriptionRow>& rows, std::optional<api::DescriptionSource> choice,
        const std::vector<std::string>& languages) const;

    infra::LibraryStore* library_;
    infra::GameStore* games_;
    infra::MediaStore* media_;
    GameConfig config_;
    std::function<domain::UnixMs()> now_;
};

}  // namespace es::srv::app
