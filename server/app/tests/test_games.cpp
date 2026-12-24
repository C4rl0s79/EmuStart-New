// Szczegóły gry i zapis opisów (ADR 0012): sanityzacja przy zapisie, wybór źródła i języka, odwołania.
#include "es/srv/app/games.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace es::srv;
namespace api = es::api;

namespace {

struct Games {
    infra::Database db;
    infra::LibraryStore library;
    infra::GameStore store;
    infra::MediaStore media;
    app::GameService service;

    static infra::Database migrated() {
        auto db = infra::Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(infra::migrate(*db, infra::server_migrations()).has_value());
        return std::move(*db);
    }
    Games()
        : db(migrated()),
          library(db),
          store(db),
          media(std::filesystem::temp_directory_path() / "es_games_test_media_unused", db),
          service(library, store, media, app::GameConfig{}, [] { return 7; }) {}

    domain::Game add(const std::string& title) {
        domain::Game g;
        g.source = api::GameSource::gog;
        g.title = title;
        g.sort_title = title;
        g.year = 1998;
        return library.save_game(g, std::to_string(next_pid++)).value();
    }
    int next_pid = 100;

    std::string text_of(domain::Id id) {
        const auto d = service.details(id).value().value();
        std::string out;
        for (const auto& b : d.description->blocks) {
            for (const auto& s : b.spans) {
                out += s.t;
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("Opisy: zapis sanityzuje, surowy tekst zostaje tylko w bazie", "[fast][games]") {
    Games g;
    const auto game = g.add("Gra");
    const auto saved = g.service.save_description(game.id, api::DescriptionSource::gog, "en",
                                                  "<p>Hi <script>x()</script></p>");
    REQUIRE(saved.has_value());
    CHECK(saved->ref_state == api::DescriptionRefState::none);

    const auto details = g.service.details(game.id).value().value();
    REQUIRE(details.description.has_value());
    CHECK(details.description->source == api::DescriptionSource::gog);
    CHECK(details.description->lang == "en");
    CHECK(api::to_json(details).find("<script") == std::string::npos);
    CHECK(api::to_json(details).find("x()") == std::string::npos);
    CHECK(g.store.descriptions(game.id).value().at(0).text_raw.find("<script>") != std::string::npos);
    CHECK(api::parse_game_details(api::to_json(details)).value() == details);

    CHECK(g.service.save_description(game.id, api::DescriptionSource::gog, "zły tag", "x").error() ==
          api::ErrorCode::validation_failed);
    CHECK(g.service.save_description(999, api::DescriptionSource::gog, "en", "x").error() ==
          api::ErrorCode::not_found);
}

TEST_CASE("Opisy: kolejnosc zrodel, jezyk z listy serwera, wybor administratora", "[fast][games]") {
    Games g;
    const auto game = g.add("Gra");
    REQUIRE(g.service.save_description(game.id, api::DescriptionSource::igdb, "pl", "igdb").has_value());
    REQUIRE(g.service.save_description(game.id, api::DescriptionSource::steam, "en", "steam en").has_value());
    CHECK(g.text_of(game.id) == "steam en");
    REQUIRE(g.service.save_description(game.id, api::DescriptionSource::steam, "pl", "steam pl").has_value());
    CHECK(g.text_of(game.id) == "steam en");
    CHECK(g.service.details(game.id, {"pl-PL", "en"}).value()->description->lang == "pl");
    CHECK(g.service.details(game.id, {"cs"}).value()->description->lang == "en");  // nieznany: angielski
    REQUIRE(g.service.save_description(game.id, api::DescriptionSource::manual, "de", "manual").has_value());
    CHECK(g.text_of(game.id) == "manual");
    REQUIRE(g.store.set_description_choice(game.id, api::DescriptionSource::igdb).has_value());
    CHECK(g.text_of(game.id) == "igdb");
    REQUIRE(g.store.set_description_choice(game.id, std::nullopt).has_value());
    CHECK(g.text_of(game.id) == "manual");
}

TEST_CASE("Opisy: nierozwiazane odwolanie GOG nie jest pokazywane, wybor przechodzi dalej", "[fast][games]") {
    Games g;
    const auto game = g.add("Gra");
    const auto ref = g.service.save_description(game.id, api::DescriptionSource::gog, "en",
                                                "<p>product_description_1207664663</p>");
    REQUIRE(ref.has_value());
    CHECK(ref->ref_state == api::DescriptionRefState::unresolved);
    REQUIRE(ref->ref.has_value());
    CHECK(ref->ref->product_id == "1207664663");
    CHECK_FALSE(g.service.details(game.id).value()->description.has_value());

    REQUIRE(g.service.save_description(game.id, api::DescriptionSource::steam, "en", "z Steam").has_value());
    CHECK(g.text_of(game.id) == "z Steam");
}

TEST_CASE("Szczegoly gry: metadane, identyfikatory, wartosc spoza kontraktu pominieta, gra usunieta",
          "[fast][games]") {
    Games g;
    const auto game = g.add("Gra");
    api::GameMeta meta;
    meta.developer = "Studio";
    meta.genres = std::vector<std::string>{"RPG", "Akcja"};
    meta.release_date = "1998-11-30";
    REQUIRE(g.store.save_meta(game.id, meta).has_value());
    REQUIRE(g.store.save_ext_id(game.id, api::GameSource::gog, "1207664663").has_value());
    REQUIRE(g.store.save_ext_id(game.id, api::GameSource::steam, "220").has_value());

    auto d = g.service.details(game.id).value().value();
    CHECK(d.meta == meta);
    REQUIRE(d.ext.has_value());
    CHECK(d.ext->gog_product_id == "1207664663");
    CHECK(d.ext->steam_appid == 220);
    CHECK(d.year == 1998);

    meta.release_date = "1998-02-30";  // importer zapisał datę spoza kalendarza
    REQUIRE(g.store.save_meta(game.id, meta).has_value());
    d = g.service.details(game.id).value().value();
    CHECK_FALSE(d.meta.has_value());
    CHECK(api::parse_game_details(api::to_json(d)).has_value());

    REQUIRE(g.library.delete_game(game.id).value());
    CHECK_FALSE(g.service.details(game.id).value().has_value());
    CHECK_FALSE(g.service.details(12345).value().has_value());
}
