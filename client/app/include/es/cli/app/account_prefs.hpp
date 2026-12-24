#pragma once

// Języki gracza i kolejność regionów (7-15): `/me/preferences` i reguły, które z nich korzystają.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Miejsce języka na liście gracza, bez odmiany (`pl-PL` = `pl`); nullopt = gracz go nie zna.
[[nodiscard]] std::optional<std::size_t> language_rank(const std::vector<std::string>& player,
                                                       std::string_view lang);
// Języki systemu bez odmian i powtórzeń, angielski na końcu.
[[nodiscard]] std::vector<std::string> player_languages(const std::vector<std::string>& system);

// Preferencje konta; konto bez zapisu dostaje języki tego komputera.
[[nodiscard]] ClientResult<api::AccountPreferences> sync_preferences(Session& session,
                                                                     const std::vector<std::string>& system);
[[nodiscard]] ClientResult<void> save_preferences(Session& session, const api::AccountPreferences& prefs);

struct TranslationOffer {
    std::int64_t original = 0;
    std::int64_t translated = 0;
    std::string original_lang;
    std::string translated_lang;

    friend bool operator==(const TranslationOffer&, const TranslationOffer&) = default;
};
// Pytanie „oryginał czy tłumaczenie”: konto nic nie wybrało, domyślna wersja jest w języku, którego gracz nie
// zna, a jest tłumaczenie fanowskie na znany. Język wersji nieustalony = bez pytania.
[[nodiscard]] std::optional<TranslationOffer> translation_offer(const api::GameDetails& game,
                                                                const std::vector<std::string>& player);

}  // namespace es::cli::app
