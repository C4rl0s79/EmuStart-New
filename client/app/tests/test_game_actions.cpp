// GameActions przeciw prawdziwemu es-server w procesie testu: gra GOG z `gog_product_id` 7 i opisem, pakiet
// `gog:7` z programem testowym jako grą.
#include "package_fixture.hpp"

#include "es/cli/app/game_actions.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"

#include <boost/json.hpp>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

std::int64_t add_game(Fixture& f, const std::string& title, std::optional<std::string> gog_pid) {
    auto db = es::db::Database::open(f.dir.path / "server" / "server.sqlite").value();
    es::srv::infra::LibraryStore library(db);
    es::srv::domain::Game g;
    g.title = title;
    g.sort_title = title;
    const auto id = library.save_game(g).value().id;
    es::srv::infra::GameStore games(db);
    if (gog_pid) {
        REQUIRE(games.save_ext_id(id, api::GameSource::gog, *gog_pid).has_value());
    }
    std::vector<api::DescriptionBlock> blocks{
        {api::DescriptionBlockType::paragraph, {{"Pierwszy akapit.", false, false}}},
        {api::DescriptionBlockType::list_item, {{"punkt", false, false}}}};
    es::srv::infra::DescriptionRow row;
    row.lang = "pl";
    row.text_raw = "x";
    row.blocks_json = api::to_json(blocks);
    REQUIRE(games.save_description(id, row).has_value());
    return id;
}

struct Client {
    app::Session session;
    es::db::Database db;
    infra::ClientRoot root;
    app::PackageInstaller installer;
    app::Launcher launcher;
    app::GameActions actions;

    explicit Client(Fixture& f)
        : session(enrolled(f), quick()),
          db(infra::open_client_db(f.dir.path / "klient" / "data" / "client.sqlite").value()),
          root(infra::ClientRoot::open(f.dir.path / "klient").value()),
          installer(session, db, root),
          launcher(session, installer, db),
          actions(session, installer, launcher) {}
};

}  // namespace

TEST_CASE("GameActions: szczegoly z opisem, instalacja do games/<install_dir>, gra, sesja, deinstalacja",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const fs::path marker = f.dir.path / "znacznik.txt";
    const std::string probe = read_file(ES_LAUNCH_PROBE);
    const std::string info = boost::json::serialize(boost::json::object{
        {"playTasks", boost::json::array{boost::json::object{{"name", "Gra"},
                                                             {"path", "game.exe"},
                                                             {"arguments", "\"" + marker.string() + "\""},
                                                             {"category", "game"},
                                                             {"isPrimary", true},
                                                             {"type", "FileTask"}}}}});
    publish(f, {{"game.exe", {probe}}, {"goggame-7.info", {info}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    const auto steam_id = add_game(f, "Bez pakietu", std::nullopt);
    Client c(f);

    auto v = c.actions.view(game_id).value();
    CHECK(v.details.title == "Gra testowa");
    CHECK(v.description == "Pierwszy akapit.\n\n• punkt");
    REQUIRE(v.package == std::optional<std::string>("gog:7"));
    CHECK(v.state == app::PackageState::none);
    CHECK_FALSE(c.actions.view(steam_id).value().package.has_value());

    REQUIRE(c.actions.install(v).has_value());
    CHECK(fs::exists(c.root.root / "games" / "Gra" / "game.exe"));  // install_dir z indeksu
    v = c.actions.view(game_id).value();
    CHECK(v.state == app::PackageState::installed);

    const auto played = c.actions.play(v);
    REQUIRE(played.has_value());
    CHECK(fs::exists(marker));
    CHECK(infra::PlayLog(c.db).pending(10).value().empty());  // sesja wysłana

    REQUIRE(c.actions.uninstall(v).has_value());
    CHECK(c.actions.view(game_id).value().state == app::PackageState::none);
}
