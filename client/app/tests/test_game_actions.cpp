// GameActions przeciw prawdziwemu es-server w procesie testu: gra GOG z `gog_product_id` 7 i opisem, pakiet
// `gog:7` z programem testowym jako grą.
#include "gog_fakes.hpp"
#include "package_fixture.hpp"

#include "es/cli/app/game_actions.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

// Klucz gry (5c-29): gra GOG o numerze `gog_pid` albo gra Steam bez pakietu (`steam:42`).
std::string add_game(Fixture& f, const std::string& title, std::optional<std::string> gog_pid) {
    auto db = open_server_db(f);
    es::srv::infra::LibraryStore library(db);
    es::srv::domain::Game g;
    g.source = gog_pid ? api::GameSource::gog : api::GameSource::steam;
    g.title = title;
    g.sort_title = title;
    const auto id = library.save_game(g).value().id;
    es::srv::infra::GameStore games(db);
    const std::string ext = gog_pid.value_or("42");
    REQUIRE(games.save_ext_id(id, g.source, ext).has_value());
    std::vector<api::DescriptionBlock> blocks{
        {api::DescriptionBlockType::paragraph, {{"Pierwszy akapit.", false, false}}},
        {api::DescriptionBlockType::list_item, {{"punkt", false, false}}}};
    es::srv::infra::DescriptionRow row;
    row.lang = "pl";
    row.text_raw = "x";
    row.blocks_json = api::to_json(blocks);
    REQUIRE(games.save_description(id, row).has_value());
    return std::string(api::to_string(g.source)) + ":" + ext;
}

struct Client {
    app::Session session;
    es::db::Database db;
    infra::ClientRoot root;
    app::PackageInstaller installer;
    app::Launcher launcher;
    FakeRegistry registry;
    int uac = 0;  // okna UAC; każde odrzucone przez „użytkownika”
    app::GogFinalizer finalizer;
    app::RuntimeProvisioner provisioner;
    app::GameActions actions;

    explicit Client(Fixture& f)
        : session(enrolled(f), quick()),
          db(infra::open_client_db(f.dir.path / "klient" / "data" / "client.sqlite").value()),
          root(infra::ClientRoot::open(f.dir.path / "klient").value()),
          installer(session, db, root),
          launcher(session, installer, db),
          finalizer(
              db, root, registry,
              [this](const fs::path&, const std::wstring&) {
                  ++uac;
                  return app::ElevatedRun{};
              },
              [](const fs::path&) { return app::ScriptFolders{}; }),
          provisioner(session, installer, db),
          actions(session, installer, launcher, finalizer, provisioner) {}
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
    const std::string script =
        R"({"actions":[{"install":{"action":"supportData","arguments":{"source":"{supportDir}/dosbox.conf",)"
        R"("target":"{app}","type":"file"}}},)"
        R"({"install":{"action":"setIni","arguments":{"filename":"{app}\\beneath.ini","section":"beneath",)"
        R"("keyName":"path","keyValue":"{app}"}}}]})";
    publish(f,
            {{"game.exe", {probe}},
             {"goggame-7.info", {info}},
             {"goggame-7.script", {script}},
             {.path = "dosbox.conf", .pieces = {"[dosbox]"}, .support = true},
             // `app/…`: do katalogu gry (pełny plik, który skrypt tylko uzupełnia), chyba że jest tam zwykły
             // plik.
             {.path = "app/beneath.ini", .pieces = {"[beneath]\r\ngameid=sky\r\n"}, .support = true},
             {.path = "readme.txt", .pieces = {"gra"}},
             {.path = "app/readme.txt", .pieces = {"wsparcie"}, .support = true}},
            "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    const auto steam_id = add_game(f, "Bez pakietu", std::nullopt);
    Client c(f);

    auto v = c.actions.view(game_id).value();
    CHECK(v.details.title == "Gra testowa");
    CHECK(v.description == "Pierwszy akapit.\n\n• punkt");
    REQUIRE(v.package == std::optional<std::string>("gog:7"));
    CHECK(v.state == app::PackageState::none);
    CHECK_FALSE(c.actions.view(steam_id).value().package.has_value());

    std::vector<std::string> notices;
    app::InstallOptions opts;
    std::vector<std::string> stages;
    opts.notice = [&](const std::string& s) { notices.push_back(s); };
    opts.stage = [&](const std::string& s) { stages.push_back(s); };
    int sessions = 0;  // 5c-23: sesja podniesienia otwierana raz na instalację i raz na naprawę
    c.actions.set_elevation([&] {
        ++sessions;
        return std::shared_ptr<void>();
    });
    REQUIRE_OK(c.actions.install(v, opts));
    CHECK(sessions == 1);
    CHECK(stages == std::vector<std::string>{"Konfiguracja gry"});  // pasek po plikach: nazwa etapu
    REQUIRE(notices.size() == 1);  // odmowa UAC: komunikat dla gracza zamiast cichego braku wpisów
    CHECK(notices.front().find("następnym uruchomieniu gry") != std::string::npos);
    const fs::path dir = c.root.root / "games" / "Gra";
    CHECK(fs::exists(dir / "game.exe"));                   // install_dir z indeksu
    CHECK(fs::exists(dir / "__support" / "dosbox.conf"));  // plik wsparcia
    CHECK(fs::exists(dir / "dosbox.conf"));                // skopiowany przez skrypt gry
    const std::string ini = read_file(dir / "beneath.ini");
    CHECK(ini.find("gameid=sky") != std::string::npos);  // plik wsparcia `app/…` w katalogu gry
    CHECK(ini.find("path=") != std::string::npos);       // i uzupełniony przez `setIni`
    CHECK_FALSE(fs::exists(dir / "__support" / "app" / "beneath.ini"));
    CHECK(read_file(dir / "readme.txt") == "gra");  // zwykły plik pakietu wygrywa
    CHECK(read_file(dir / "__support" / "app" / "readme.txt") == "wsparcie");
    CHECK(c.uac == 1);                                                       // jedno okno UAC na grę
    CHECK(c.finalizer.state("gog:7").value() == std::optional<bool>(true));  // odmowa: HKLM do ponowienia
    v = c.actions.view(game_id).value();
    CHECK(v.state == app::PackageState::installed);
    CHECK(v.unfinished);  // 8-35: strona gry mówi, że przygotowanie czeka na zgodę

    const auto played = c.actions.play(v);
    REQUIRE(played.has_value());
    CHECK(c.uac == 2);  // GRAJ ponawia okno UAC dla wpisów HKLM; odmowa nie blokuje gry

    // NAPRAW: ponowne okno UAC, sprawdzenie plików, komunikat dla gracza.
    notices.clear();
    REQUIRE_OK(c.actions.repair(c.actions.view(game_id).value(), opts));
    CHECK(c.uac == 3);
    CHECK(sessions == 3);  // 5c-39: instalacja + GRAJ (pending HKLM) + NAPRAW
    REQUIRE(notices.size() == 2);
    CHECK(notices.back() == "Gra sprawdzona: pliki w porządku.");
    std::ofstream(dir / "game.exe", std::ios::binary | std::ios::trunc) << "zepsuty";
    notices.clear();
    REQUIRE_OK(c.actions.repair(c.actions.view(game_id).value(), opts));
    CHECK(notices.back().starts_with("Uszkodzone pliki gry: 1."));
    CHECK(fs::exists(marker));
    CHECK(infra::PlayLog(c.db).pending(10).value().empty());  // sesja wysłana

    REQUIRE_OK(c.actions.uninstall(v));
    CHECK(sessions == 5);  // + drugi NAPRAW + odinstalowanie (5c-39)
    CHECK(c.actions.view(game_id).value().state == app::PackageState::none);
    CHECK_FALSE(fs::exists(dir));  // także plik ze skryptu
    CHECK_FALSE(c.finalizer.state("gog:7").value().has_value());
}

TEST_CASE("GameActions: domyslny wybor jezyka bez pytania uzytkownika", "[fast][client]") {
    namespace mf = es::manifest;
    mf::EsIndex index;
    index.units = {mf::IndexUnit{.key = "a", .languages = {"de"}},
                   mf::IndexUnit{.key = "b", .languages = {"en-US"}}, mf::IndexUnit{.key = "c"}};
    CHECK(app::default_selection(index).languages == std::vector<std::string>{"en-US"});
    index.units[1].languages = {"pl"};
    CHECK(app::default_selection(index).primary_language == "de");  // bez angielskiego: pierwszy z indeksu
    index.units = {mf::IndexUnit{.key = "c"}};
    CHECK(app::default_selection(index).languages.empty());
    CHECK(mf::select_units(index, app::default_selection(index)).size() == 1);

    // Wybór gracza: domyślny pierwszy na liście, tylko języki z indeksu, pierwszy wybrany = główny.
    index.units = {mf::IndexUnit{.key = "a", .languages = {"de"}},
                   mf::IndexUnit{.key = "b", .languages = {"pl"}},
                   mf::IndexUnit{.key = "e", .languages = {"en"}}};
    CHECK(app::index_languages(index) == std::vector<std::string>{"en", "de", "pl"});
    CHECK(app::index_languages(index, {"pl-PL", "en"}) == std::vector<std::string>{"pl", "de", "en"});
    CHECK(app::default_selection(index, {"cs"}).primary_language == "en");  // brak języka gracza: angielski
    const auto pl = app::chosen_selection(index, {"pl", "xx", "de", "pl"});
    CHECK(pl.languages == std::vector<std::string>{"pl", "de"});
    CHECK(pl.primary_language == "pl");
    CHECK(app::chosen_selection(index, {"xx"}).primary_language == "en");  // spoza indeksu: domyślny
    CHECK(app::chosen_selection(index, {}).languages == std::vector<std::string>{"en"});
    // 5c-16: języki się wykluczają — tylko pierwszy wybrany.
    index.source_fields["single_language"] = true;
    CHECK(app::single_language(index));
    CHECK(app::chosen_selection(index, {"pl", "de"}).languages == std::vector<std::string>{"pl"});
    index.source_fields.erase("single_language");

    // 5c-8: DLC (jednostki innego produktu niż gra) domyślnie wszystkie; wybór tylko z indeksu.
    index.package_id = "gog:7";
    index.units = {mf::IndexUnit{.key = "a", .product_id = "7"},
                   mf::IndexUnit{.key = "b", .product_id = "20"},
                   mf::IndexUnit{.key = "c", .product_id = "21"}};
    CHECK(app::default_selection(index).dlcs == std::vector<std::string>{"20", "21"});
    CHECK(app::chosen_selection(index, {}, std::vector<std::string>{"21", "99"}).dlcs ==
          std::vector<std::string>{"21"});
    CHECK(app::chosen_selection(index, {}, std::vector<std::string>{}).dlcs.empty());
}

TEST_CASE("GameActions: dwie gry z ta sama zaleznoscia gogr - redist raz, pliki do ostatniej gry",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"__redist/MSVC2017/vcredist_x86.exe", {"MZ"}}}, "1", 60'000, "gogr:MSVC2017", "MSVC2017");
    publish(f, {{"a.txt", {"gra siedem"}}}, "1", 60'000, "gog:7", "Gra7", {"gogr:MSVC2017"});
    publish(f, {{"b.txt", {"gra osiem"}}}, "1", 60'000, "gog:8", "Gra8", {"gogr:MSVC2017"});
    const auto seven = add_game(f, "Siedem", std::string("7"));
    const auto eight = add_game(f, "Osiem", std::string("8"));
    Client c(f);
    int redist_runs = 0;
    bool launch_fails = true;  // pierwsza próba: Windows nie uruchamia instalatora (np. ramdysk)
    c.finalizer.set_redist_runner([&](const fs::path& exe, const std::wstring&, std::string_view id) {
        CHECK(exe.filename() == "vcredist_x86.exe");
        CHECK(id == "MSVC2017");
        if (launch_fails) {
            return app::RedistOutcome{app::RedistOutcome::Kind::failed, 0,
                                      "Windows nie uruchomił instalatora jako administrator: atrapa"};
        }
        ++redist_runs;
        return app::RedistOutcome{app::RedistOutcome::Kind::done, 0, "atrapa"};
    });

    auto v7 = c.actions.view(seven).value();
    auto v8 = c.actions.view(eight).value();
    {
        std::string notes;
        app::InstallOptions o;
        o.notice = [&](const std::string& n) { notes += n; };
        REQUIRE_OK(c.actions.install(v7, o));
        CHECK(notes.find("Biblioteka MSVC2017 nie zainstalowała się: Windows nie uruchomił") !=
              std::string::npos);
        REQUIRE_OK(c.actions.uninstall(c.actions.view(seven).value()));
        launch_fails = false;
        v7 = c.actions.view(seven).value();
    }
    REQUIRE_OK(c.actions.install(v7));
    REQUIRE_OK(c.actions.install(v8));
    const fs::path redist = c.root.root / "redist" / "MSVC2017";
    CHECK(fs::exists(redist / "__redist" / "MSVC2017" / "vcredist_x86.exe"));
    CHECK(redist_runs == 1);  // raz na komputer, druga gra bez okna UAC
    CHECK(c.finalizer.users_of("gogr:MSVC2017", "nikt").value() == 2);

    REQUIRE_OK(c.actions.uninstall(c.actions.view(seven).value()));
    CHECK(fs::exists(redist));  // druga gra wciąż go używa
    CHECK(fs::exists(c.root.root / "games" / "Gra8" / "b.txt"));
    REQUIRE_OK(c.actions.uninstall(c.actions.view(eight).value()));
    CHECK_FALSE(fs::exists(redist));  // ostatnia gra: pliki zależności usunięte
}

TEST_CASE("GameActions: extras przed gra, przeniesienie do gry, zostawienie i usuniecie przy deinstalacji",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/manual.pdf", {"podrecznik"}}}, "1", 60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path in_extras = c.root.root / "extras" / "Gra" / "extras" / "manual.pdf";
    const fs::path in_game = c.root.root / "games" / "Gra" / "extras" / "manual.pdf";

    auto v = c.actions.view(game_id).value();
    REQUIRE(v.extras == std::optional<std::string>("gogx:7"));
    CHECK_FALSE(v.extras_installed);
    CHECK(v.extras_bytes == std::string("podrecznik").size());

    // Gra niezainstalowana: extras/<Gra>.
    REQUIRE_OK(c.actions.install_extras(v));
    CHECK(read_file(in_extras) == "podrecznik");
    v = c.actions.view(game_id).value();
    CHECK(v.extras_installed);
    CHECK(v.extras_dir == c.root.root / "extras" / "Gra" / "extras");

    // Instalacja gry przenosi extras do jej katalogu.
    REQUIRE_OK(c.actions.install(v));
    CHECK(read_file(in_game) == "podrecznik");
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra"));
    v = c.actions.view(game_id).value();
    CHECK(v.extras_dir == c.root.root / "games" / "Gra" / "extras");

    // Odinstalowanie z zostawieniem extras: wracają do extras/<Gra>, gra znika.
    REQUIRE_OK(c.actions.uninstall(v, true));
    CHECK(read_file(in_extras) == "podrecznik");
    CHECK_FALSE(fs::exists(c.root.root / "games" / "Gra"));
    CHECK(c.installer.verify("gogx:7").value().empty());

    // Ponowna instalacja z extras już na dysku, potem odinstalowanie bez zostawiania: nic nie zostaje.
    v = c.actions.view(game_id).value();
    REQUIRE_OK(c.actions.install(v, {}, {}, true));
    CHECK(fs::exists(in_game));
    REQUIRE_OK(c.actions.uninstall(c.actions.view(game_id).value(), false));
    CHECK_FALSE(fs::exists(c.root.root / "games" / "Gra"));
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra"));
    CHECK_FALSE(c.actions.view(game_id).value().extras_installed);
}

TEST_CASE("GameActions: instalacja z extras pobiera je po grze", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/mapa.zip", {"mapa"}}}, "1", 60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    std::vector<std::string> stages;
    app::InstallOptions opts;
    opts.stage = [&](const std::string& s) { stages.push_back(s); };
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value(), opts, {}, true));
    CHECK(read_file(c.root.root / "games" / "Gra" / "extras" / "mapa.zip") == "mapa");  // archiwum bez zmian
    CHECK(stages.back() == "Extras");
}

TEST_CASE("GameActions: wybor plikow extras, zmiana wyboru i usuniecie extras bez gry", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/manual.pdf", {"podrecznik"}}, {"extras/stara_wersja.zip", {"stara gra"}}}, "1",
            60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path dir = c.root.root / "extras" / "Gra" / "extras";

    auto v = c.actions.view(game_id).value();
    REQUIRE(v.extras_files.size() == 2);
    CHECK(std::ranges::all_of(v.extras_files, [](const app::ExtrasFile& e) { return e.selected; }));

    // Pominięta stara wersja gry nie trafia na dysk; lista pokazuje ją jako niewybraną.
    REQUIRE_OK(c.actions.install_extras(v, {}, {"extras/stara_wersja.zip"}));
    CHECK(read_file(dir / "manual.pdf") == "podrecznik");
    CHECK_FALSE(fs::exists(dir / "stara_wersja.zip"));
    v = c.actions.view(game_id).value();
    REQUIRE(v.extras_files.size() == 2);
    for (const app::ExtrasFile& e : v.extras_files) {
        CHECK(e.selected == (e.path == "extras/manual.pdf"));
    }

    // Zmiana wyboru: dociągnięty plik wybrany, odznaczony usunięty.
    REQUIRE_OK(c.actions.choose_extras(v, {"extras/manual.pdf"}));
    CHECK(read_file(dir / "stara_wersja.zip") == "stara gra");
    CHECK_FALSE(fs::exists(dir / "manual.pdf"));
    CHECK(c.installer.verify("gogx:7").value().empty());

    // Wybór zapamiętany: kolejna zmiana bez zmian w wyborze nic nie psuje.
    v = c.actions.view(game_id).value();
    for (const app::ExtrasFile& e : v.extras_files) {
        CHECK(e.selected == (e.path == "extras/stara_wersja.zip"));
    }

    // Usunięcie extras bez zainstalowanej gry.
    REQUIRE_OK(c.actions.remove_extras(v));
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra"));
    v = c.actions.view(game_id).value();
    CHECK_FALSE(v.extras_installed);
    CHECK(v.extras == std::optional<std::string>("gogx:7"));  // nadal do pobrania
}

TEST_CASE("GameActions 5c-17: extras usuniete recznie - czesc do dociagniecia, wszystkie = do pobrania",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/manual.pdf", {"podrecznik"}}, {"extras/mapa.zip", {"mapa"}}}, "1", 60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path dir = c.root.root / "extras" / "Gra" / "extras";
    REQUIRE_OK(c.actions.install_extras(c.actions.view(game_id).value(), {}, {}));

    // Jeden plik usunięty ręcznie: extras nadal na dysku, brakujący pokazany jako niewybrany.
    fs::remove(dir / "mapa.zip");
    auto v = c.actions.view(game_id).value();
    CHECK(v.extras_installed);
    for (const app::ExtrasFile& e : v.extras_files) {
        CHECK(e.selected == (e.path == "extras/manual.pdf"));
    }
    // Zaznaczenie go z powrotem dociąga plik.
    REQUIRE_OK(c.actions.choose_extras(v, {}));
    CHECK(read_file(dir / "mapa.zip") == "mapa");
    CHECK(c.installer.verify("gogx:7").value().empty());

    // Cały katalog usunięty ręcznie: klient zapomina extras, są znów do pobrania.
    fs::remove_all(c.root.root / "extras" / "Gra");
    v = c.actions.view(game_id).value();
    CHECK_FALSE(v.extras_installed);
    CHECK(v.extras == std::optional<std::string>("gogx:7"));
    CHECK(v.extras_bytes > 0);
    CHECK(std::ranges::all_of(v.extras_files, [](const app::ExtrasFile& e) { return e.selected; }));
    REQUIRE_OK(c.actions.install_extras(v, {}, {}));
    CHECK(read_file(dir / "manual.pdf") == "podrecznik");
}

// 5c-26: ścieżka z UTF-8 przez stronę kodową ANSI nie trafiała w plik zapisany przez instalator — extras
// z polskimi znakami wyglądały na usunięte ręcznie, a ich wpis (z plikami) był kasowany.
TEST_CASE("GameActions 5c-26: extras z polskimi znakami w nazwie zostaja zainstalowane", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/Ścieżka dźwiękowa.zip", {"muzyka"}}}, "1", 60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    REQUIRE_OK(c.actions.install_extras(c.actions.view(game_id).value(), {}, {}));
    const fs::path file =
        c.root.root / "extras" / "Gra" / "extras" / es::common::path_of("Ścieżka dźwiękowa.zip");
    REQUIRE(read_file(file) == "muzyka");

    const auto v = c.actions.view(game_id).value();
    CHECK(v.extras_installed);
    REQUIRE(v.extras_files.size() == 1);
    CHECK(v.extras_files[0].selected);
    CHECK(read_file(file) == "muzyka");
}

TEST_CASE("GameActions 5c-8: DLC - wszystkie przy instalacji, nazwy z indeksu, zmiana wyboru",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1", 60'000, "gog:7", "Gra", {},
            {{"21", "Zestaw zbroi", {{"dlc/zbroja.pak", {"zbroja"}}}},
             {"20", "Dodatek fabularny", {{"dlc/fabula.pak", {"fabula"}}}}});
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path dir = c.root.root / "games" / "Gra";

    auto v = c.actions.view(game_id).value();
    REQUIRE(v.dlcs.size() == 2);
    CHECK(v.dlcs[0].title == "Dodatek fabularny");  // po nazwie
    CHECK(v.dlcs[0].product_id == "20");
    CHECK(v.dlcs[0].size == 6);
    CHECK(std::ranges::all_of(v.dlcs, [](const app::DlcView& d) { return d.selected; }));
    // 8-38: koszt z planu pakietu; odznaczone dodatki go zmniejszają, extras zwiększają.
    REQUIRE(v.cost.has_value());
    CHECK(v.cost->download > 0);
    CHECK(v.cost->place.free.value_or(0) > 0);
    const auto bare = c.actions.cost(*v.package, {}, std::vector<std::string>{}, 0);
    REQUIRE(bare.has_value());
    CHECK(bare->disk < v.cost->disk);
    const auto more = c.actions.cost(*v.package, {}, std::vector<std::string>{}, 1000);
    CHECK(more.value().download == bare->download + 1000);

    // Instalacja bez jednego DLC.
    REQUIRE_OK(c.actions.install(v, {}, {}, false, {}, std::vector<std::string>{"20"}));
    CHECK(read_file(dir / "dlc" / "fabula.pak") == "fabula");
    CHECK_FALSE(fs::exists(dir / "dlc" / "zbroja.pak"));
    v = c.actions.view(game_id).value();
    REQUIRE(v.dlcs.size() == 2);
    CHECK(v.dlcs[0].selected);
    CHECK_FALSE(v.dlcs[1].selected);

    // Zmiana wyboru: nowe DLC dociągnięte, odznaczone usunięte; gra zostaje.
    REQUIRE_OK(c.actions.choose_dlcs(v, {"21"}));
    CHECK(read_file(dir / "dlc" / "zbroja.pak") == "zbroja");
    CHECK_FALSE(fs::exists(dir / "dlc" / "fabula.pak"));
    CHECK(read_file(dir / "game.exe") == "gra");
    CHECK(c.installer.verify("gog:7").value().empty());
    v = c.actions.view(game_id).value();
    CHECK_FALSE(v.dlcs[0].selected);
    CHECK(v.dlcs[1].selected);

    // Przerwana instalacja wznowiona bez pytania: wybór z początku, nie domyślny.
    REQUIRE_OK(c.actions.uninstall(v));
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value(), {}, {}, false, {},
                                 std::vector<std::string>{"20"}));
    REQUIRE(c.db.execute("UPDATE packages_installed SET state = 'installing' WHERE package_id = 'gog:7'")
                .has_value());
    v = c.actions.view(game_id).value();
    REQUIRE(v.state == app::PackageState::installing);
    REQUIRE_OK(c.actions.install(v));
    CHECK(fs::exists(dir / "dlc" / "fabula.pak"));
    CHECK_FALSE(fs::exists(dir / "dlc" / "zbroja.pak"));
    v = c.actions.view(game_id).value();

    // Domyślnie (bez wyboru) wszystkie DLC.
    REQUIRE_OK(c.actions.uninstall(v));
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value()));
    CHECK(fs::exists(dir / "dlc" / "fabula.pak"));
    CHECK(fs::exists(dir / "dlc" / "zbroja.pak"));
}

TEST_CASE("GameActions: odinstalowanie wybranych czesci - gra, pojedyncze extras, wszystko",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"gra"}}}, "1");
    publish(f, {{"extras/manual.pdf", {"podrecznik"}}, {"extras/mapa.zip", {"mapa"}}}, "1", 60'000, "gogx:7");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path game_dir = c.root.root / "games" / "Gra";
    const fs::path kept_dir = c.root.root / "extras" / "Gra" / "extras";

    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value(), {}, {}, true));
    REQUIRE(fs::exists(game_dir / "extras" / "mapa.zip"));

    // Gra i jeden plik extras: drugi wraca do extras/<Gra>.
    REQUIRE_OK(c.actions.remove(c.actions.view(game_id).value(), true, {"extras/manual.pdf"}));
    CHECK_FALSE(fs::exists(game_dir));
    CHECK(read_file(kept_dir / "mapa.zip") == "mapa");
    CHECK_FALSE(fs::exists(kept_dir / "manual.pdf"));
    auto v = c.actions.view(game_id).value();
    CHECK(v.state == app::PackageState::none);
    CHECK(v.extras_installed);

    // Same extras bez gry: wszystkie zaznaczone = usunięte.
    REQUIRE_OK(c.actions.remove(v, false, {"extras/mapa.zip"}));
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra"));
    CHECK_FALSE(c.actions.view(game_id).value().extras_installed);

    // Wszystko naraz.
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value(), {}, {}, true));
    v = c.actions.view(game_id).value();
    REQUIRE_OK(c.actions.remove(v, true, {"extras/manual.pdf", "extras/mapa.zip"}));
    CHECK_FALSE(fs::exists(game_dir));
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra"));
    v = c.actions.view(game_id).value();
    CHECK(v.state == app::PackageState::none);
    CHECK_FALSE(v.extras_installed);
}

TEST_CASE("GameActions 5c-43: repair wypelnia pelne GogInstallInfo dla przerwanej finalizacji",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string info = boost::json::serialize(
        boost::json::object{{"playTasks", boost::json::array{boost::json::object{{"name", "Gra"},
                                                                                 {"path", "game.exe"},
                                                                                 {"category", "game"},
                                                                                 {"isPrimary", true},
                                                                                 {"type", "FileTask"}}}}});
    const std::string script =
        R"({"actions":[{"install":{"action":"setIni","arguments":{"filename":"{app}\\repair.ini",)"
        R"("section":"sec","keyName":"k","keyValue":"ok"}}}]})";
    publish(f, {{"game.exe", {"gra"}}, {"goggame-7.info", {info}}, {"goggame-7.script", {script}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value()));
    const fs::path ini = c.root.root / "games" / "Gra" / "repair.ini";
    REQUIRE(fs::exists(ini));
    // Symulacja przerwanej finalizacji przed krokiem `done`: usuwamy stan w bazie i wynikowy plik.
    fs::remove(ini);
    REQUIRE(c.db.execute("DELETE FROM finalize_steps WHERE package_id='gog:7'").has_value());
    REQUIRE_OK(c.actions.repair(c.actions.view(game_id).value()));
    CHECK(fs::exists(ini));
    CHECK(read_file(ini).find("ok") != std::string::npos);
}

TEST_CASE("6b-13: zainstalowana gra GOG startuje bez serwera", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string info = boost::json::serialize(
        boost::json::object{{"playTasks", boost::json::array{boost::json::object{{"name", "Gra"},
                                                                                 {"path", "game.exe"},
                                                                                 {"category", "game"},
                                                                                 {"isPrimary", true},
                                                                                 {"type", "FileTask"}}}}});
    publish(f, {{"game.exe", {read_file(ES_LAUNCH_PROBE)}}, {"goggame-7.info", {info}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    auto v = c.actions.view(game_id);
    REQUIRE_OK(v);
    REQUIRE_OK(c.actions.install(*v));
    CHECK_FALSE(c.session.offline());
    // Lista bez serwera: tylko zainstalowane.
    infra::LibraryCache cache(c.db);
    api::LibraryPage page;
    page.upserts = {{.id = game_id, .title = "Gra testowa", .sort_title = "Gra testowa"},
                    {.id = "gog:42", .title = "Inna", .sort_title = "Inna"}};
    REQUIRE(cache.apply(page, true).has_value());
    CHECK(cache.all()->size() == 2);
    const auto local = cache.all(true);
    REQUIRE(local.has_value());
    REQUIRE(local->size() == 1);
    CHECK(local->front().id == game_id);
    // Audyt A-04: ponowienia dopiero po pierwszej odpowiedzi serwera w tym uruchomieniu.
    int waits = 0;
    es::net::HttpsOptions http;
    http.timeout = std::chrono::milliseconds(300);
    http.sleep = [&waits](std::chrono::milliseconds) { ++waits; };
    app::Session fresh(c.session.identity(), http);
    f.admin.reset();
    f.server.reset();
    CHECK_FALSE(fresh.access_token().has_value());
    CHECK(waits == 0);
    v = c.actions.view(game_id);
    REQUIRE_OK(v);
    CHECK(c.session.offline());
    CHECK(v->details.title == "Gra testowa");
    CHECK(v->state == app::PackageState::installed);
    REQUIRE_OK(c.actions.play(*v));
    // Uruchomiony program może się jeszcze zamykać i trzymać swój plik.
    auto removed = c.actions.uninstall(*v);
    for (int i = 0; i < 100 && !removed; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        removed = c.actions.uninstall(*v);
    }
    REQUIRE_OK(removed);
    CHECK(cache.all(true)->empty());
}

TEST_CASE("6b-18: gra z dysku przylaczona - zgodne pliki zostaja, inne sa pobrane, anulowanie nic nie kasuje",
          "[fast][client]") {
    Fixture f;
    const fs::path root = f.dir.path / "klient";
    fs::create_directories(root / "data");
    const std::string probe = read_file(ES_LAUNCH_PROBE);
    const std::string info =
        R"({"gameId":"7","rootGameId":"7","buildId":"1","playTasks":[{"name":"Gra","path":"game.exe",)"
        R"("category":"game","isPrimary":true,"type":"FileTask"}]})";
    publish(
        f, {{"game.exe", {probe}}, {"goggame-7.info", {info}}, {"readme.txt", {"nowe"}}, {"brak.txt", {"b"}}},
        "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    const fs::path dir = root / "games" / "Stary folder";
    fs::create_directories(dir);
    const auto put = [&](const char* name, const std::string& body) {
        std::ofstream(dir / name, std::ios::binary) << body;
    };
    put("game.exe", probe);
    put("goggame-7.info", info);
    put("readme.txt", "mod!");  // ten sam rozmiar, inna treść
    put("zapis.sav", "moje");
    const auto old = fs::file_time_type::clock::now() - std::chrono::hours(48);
    fs::last_write_time(dir / "game.exe", old);

    Client c(f);
    const auto found = app::find_games(root, "games");
    REQUIRE(found.size() == 1);
    const auto view = c.actions.view(game_id).value();

    app::InstallOptions cancel;
    std::atomic<int> n{0};
    cancel.cancel = [&] { return ++n > 1; };
    CHECK(c.actions.adopt(view, found[0], cancel).error().code == app::ClientErrc::cancelled);
    CHECK(read_file(dir / "game.exe") == probe);
    CHECK(fs::exists(dir / "goggame-7.info"));
    CHECK(fs::exists(dir / "readme.txt"));
    CHECK(read_file(dir / "zapis.sav") == "moje");

    // Przerwanie już przy pierwszym sprawdzanym pliku: nic z folderu gracza nie znika.
    cancel.cancel = [] { return true; };
    CHECK(c.actions.adopt(view, found[0], cancel).error().code == app::ClientErrc::cancelled);
    CHECK(read_file(dir / "game.exe") == probe);
    CHECK(read_file(dir / "readme.txt") == "mod!");
    CHECK_FALSE(infra::PackageStore(c.db).find("gog:7").value().has_value());

    app::InstallOptions shown;
    std::vector<std::string> stages;
    std::uint64_t checked = 0;
    std::uint64_t to_check = 0;
    shown.stage = [&](const std::string& s) { stages.push_back(s); };
    shown.progress = [&](std::uint64_t done, std::uint64_t total) {
        if (stages.size() == 1) {
            CHECK(done >= checked);
            checked = done;
            to_check = total;
        }
    };
    REQUIRE_OK(c.actions.adopt(view, found[0], shown));
    REQUIRE(stages.size() >= 2);
    CHECK(stages[0] == "Sprawdzanie plików");
    CHECK(stages[1] == "Pobieranie plików");
    CHECK(to_check == probe.size() + info.size() + 4);  // z „readme.txt” o tym samym rozmiarze
    CHECK(checked == to_check);
    CHECK(c.actions.view(game_id).value().state == app::PackageState::installed);
    CHECK(fs::last_write_time(dir / "game.exe") == old);  // nie pobrany ponownie
    CHECK(read_file(dir / "readme.txt") == "nowe");
    CHECK(read_file(dir / "brak.txt") == "b");
    CHECK(read_file(dir / "zapis.sav") == "moje");
    CHECK_FALSE(fs::exists(root / "games" / "Gra testowa"));
}

TEST_CASE("6b-18: folder gier z ustawien poza katalogiem klienta", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {read_file(ES_LAUNCH_PROBE)}}, {"readme.txt", {"gra"}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    const fs::path other = f.dir.path / "Inny dysk";
    fs::create_directories(other);
    infra::UpdateStore settings(c.db);
    REQUIRE(settings.set_setting(app::kGamesDirKey, other.generic_string()).has_value());

    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value()));
    CHECK_FALSE(fs::exists(f.dir.path / "klient" / "games"));
    const auto rel = infra::PackageStore(c.db).find("gog:7").value()->rel_dir;
    CHECK(rel.starts_with(other.generic_string()));
    CHECK(read_file(fs::path(rel) / "readme.txt") == "gra");
    CHECK(c.installer.verify("gog:7").value().empty());
    REQUIRE_OK(c.actions.uninstall(c.actions.view(game_id).value(), false));
    CHECK_FALSE(fs::exists(fs::path(rel) / "readme.txt"));
    CHECK(fs::exists(other));
}

TEST_CASE("8-107: strona gry pokazuje nowsza wersje i ja instaluje", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f, {{"game.exe", {"stara"}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    CHECK_FALSE(c.actions.view(game_id).value().newer);
    publish(f, {{"game.exe", {"nowa"}}}, "2");
    const auto v = c.actions.view(game_id);
    REQUIRE_OK(v);
    CHECK(v->newer);
    REQUIRE_OK(c.actions.update(*v));
    CHECK(read_file(f.dir.path / "klient/games/Gra/game.exe") == "nowa");
    CHECK_FALSE(c.actions.view(game_id).value().newer);
}

TEST_CASE("8-109: aktualizacja pobiera nowa biblioteke i wykonuje nowe kroki gry", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const auto script = [](const std::string& value) {
        return R"({"actions":[{"install":{"action":"setIni","arguments":{"filename":"{app}\\gra.ini",)"
               R"("section":"a","keyName":"b","keyValue":")" +
               value + R"("}}}]})";
    };
    publish(f, {{"__redist/MSVC2017/vcredist_x86.exe", {"MZ"}}}, "1", 60'000, "gogr:MSVC2017", "MSVC2017");
    publish(f, {{"goggame-7.script", {script("1")}}}, "1");
    const auto game_id = add_game(f, "Gra testowa", std::string("7"));
    Client c(f);
    c.installer.set_before_update(
        [&](const std::string& p, const app::InstallOptions& o) { return c.actions.before_update(p, o); });
    c.installer.set_after_update([&](const std::string& p) { c.actions.after_update(p); });
    int runs = 0;
    c.finalizer.set_redist_runner([&](const fs::path&, const std::wstring&, std::string_view) {
        ++runs;
        return app::RedistOutcome{app::RedistOutcome::Kind::done, 0, "atrapa"};
    });
    REQUIRE_OK(c.actions.install(c.actions.view(game_id).value()));
    publish(f, {{"goggame-7.script", {script("2")}}}, "2", 60'000, "gog:7", "Gra", {"gogr:MSVC2017"});

    // W tle: pliki i ustawienia od razu, biblioteka czeka na gracza.
    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK(read_file(f.dir.path / "klient/games/Gra/gra.ini").find("b=2") != std::string::npos);
    CHECK(runs == 0);
    const auto v = c.actions.view(game_id);
    REQUIRE_OK(v);
    CHECK(v->unfinished);
    REQUIRE_OK(c.actions.update(*v));
    CHECK(runs == 1);
    CHECK(c.finalizer.users_of("gogr:MSVC2017", "nikt").value() == 1);
}
