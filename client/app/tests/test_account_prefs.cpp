// 7-15: języki gracza i pytanie o tłumaczenie.
#include "server_fixture.hpp"

#include "es/cli/app/account_prefs.hpp"

using namespace es::cli;
using namespace es_cli_test;
using es::api::RomVariant;
using Langs = std::vector<std::string>;

TEST_CASE("Jezyki gracza: z systemu, angielski na koncu, zapis na koncie", "[fast][client]") {
    CHECK(app::player_languages({"pl-PL", "pl", "de-DE"}) == Langs{"pl", "de", "en"});
    CHECK(app::player_languages({"en-US", "en", "fr-FR"}) == Langs{"en", "fr"});
    CHECK(app::player_languages({}) == Langs{"en"});

    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto first = app::sync_preferences(session, {"de-DE"});
    REQUIRE(first.has_value());
    CHECK(first->rom_languages == Langs{"de", "en"});
    CHECK(first->rom_regions == Langs{"USA", "World", "Europe", "Japan"});
    // Drugi komputer z innym Windows nie nadpisuje wyboru konta.
    CHECK(app::sync_preferences(session, {"fr-FR"}).value().rom_languages == Langs{"de", "en"});
    first->rom_languages = {"es"};
    REQUIRE_OK(app::save_preferences(session, *first));
    CHECK(app::sync_preferences(session, {"fr-FR"}).value().rom_languages == Langs{"es"});
}

TEST_CASE("Pytanie o tlumaczenie: tylko gdy gracz nie zna jezyka domyslnej wersji", "[fast][client]") {
    es::api::GameDetails game;
    const auto variant = [](std::int64_t id, Langs regions, std::optional<std::string> translation) {
        RomVariant v;
        v.id = id;
        v.regions = std::move(regions);
        v.translation_lang = std::move(translation);
        return v;
    };
    game.variants = {variant(1, {"Japan"}, std::nullopt), variant(2, {"Japan"}, "en"),
                     variant(3, {"Japan"}, "pl"), variant(4, {"Japan"}, "und")};
    game.variants[0].is_default = true;
    CHECK(app::translation_offer(game, {"pl", "en"}) == app::TranslationOffer{1, 3, "ja", "pl"});
    CHECK(app::translation_offer(game, {"en"}) == app::TranslationOffer{1, 2, "ja", "en"});
    CHECK_FALSE(app::translation_offer(game, {"ja", "en"}));  // zna japoński
    CHECK_FALSE(app::translation_offer(game, {"cs"}));        // brak tłumaczenia dla niego

    game.variants[0].languages = {"en", "ja"};  // wydanie japońskie z angielskim w środku
    CHECK_FALSE(app::translation_offer(game, {"en"}));
    game.variants[0].languages.clear();
    game.variants[0].regions = {"Asia"};  // język nieustalony
    CHECK_FALSE(app::translation_offer(game, {"en"}));
    game.variants[0].regions = {"Germany"};  // nie tylko Japonia
    CHECK(app::translation_offer(game, {"en"}).has_value());
    game.variants[1].hidden = true;
    CHECK_FALSE(app::translation_offer(game, {"en"}));
    game.variants[1].hidden = false;
    game.variant_choice = 1;  // już wybrał oryginał
    CHECK_FALSE(app::translation_offer(game, {"en"}));
}
