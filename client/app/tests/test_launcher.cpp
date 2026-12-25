// Launcher przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.7, T-71): gra z pakietu to program
// testowy, który uruchamia potomka i kończy się od razu; sesje gry idą do `POST /me/sessions`.
#include "package_fixture.hpp"

#include "es/cli/app/gog_inno.hpp"
#include "es/cli/app/launcher.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/srv/infra/library_store.hpp"

#include <boost/json.hpp>

#include <cstdlib>
#include <random>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

struct Client {
    app::Session session;
    es::db::Database db;
    infra::ClientRoot root;
    app::PackageInstaller installer;
    app::Launcher launcher;

    explicit Client(Fixture& f)
        : session(enrolled(f), quick()),
          db(infra::open_client_db(f.dir.path / "klient" / "data" / "client.sqlite").value()),
          root(infra::ClientRoot::open(f.dir.path / "klient").value()),
          installer(session, db, root),
          launcher(session, installer, db) {}

    [[nodiscard]] fs::path game() const { return root.root / "games" / "Gra"; }
};

std::string task(const std::string& name, const std::string& path, const std::string& args, bool primary,
                 const std::string& category = "game") {
    return boost::json::serialize(boost::json::object{{"name", name},
                                                      {"path", path},
                                                      {"arguments", args},
                                                      {"category", category},
                                                      {"isPrimary", primary},
                                                      {"type", "FileTask"}});
}

void install(Fixture& f, Client& c, const fs::path& marker) {
    const std::string probe = read_file(ES_LAUNCH_PROBE);
    REQUIRE(probe.size() > 1000);
    // Ścieżka znacznika ze spacją przez argumenty zadania (cytowanie jak w GOG).
    const std::string info = R"({"gameId":"7","playTasks":[)" + task("Dodatek", "bin\\game.exe", "x", false) +
                             "," + task("Gra", "bin\\game.exe", "\"" + marker.string() + "\" \"a b\"", true) +
                             "," + task("Instrukcja", "docs/readme.txt", "", false, "document") + "]}";
    publish(f,
            {{"bin/game.exe", {probe.substr(0, probe.size() / 2), probe.substr(probe.size() / 2)}},
             {"goggame-7.info", {info}},
             {"docs/readme.txt", {"czytaj"}}},
            "1");
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
}

}  // namespace

TEST_CASE("Launcher: zadania z goggame.info, gra czeka na drzewo, sesja idzie na serwer", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    const fs::path marker = f.dir.path / "znacznik gry.txt";
    install(f, c, marker);
    std::int64_t game = 0;  // numer wewnętrzny serwera gry `gog:7` (sesje przychodzą z kluczem, 5c-29)
    {
        auto sdb = open_server_db(f);
        es::srv::domain::Game g;
        g.title = "Gra";
        g.sort_title = "gra";
        game = es::srv::infra::LibraryStore(sdb).save_game(g, "7").value().id;
    }

    const auto tasks = c.launcher.tasks("gog:7").value();
    REQUIRE(tasks.size() == 2);
    CHECK(tasks[0].name == "Gra");
    CHECK(tasks[0].primary);
    CHECK(tasks[0].path == "bin/game.exe");

    c.launcher.set_stopping([] { return true; });  // 8-24: zamykany program nie uruchamia gry
    CHECK(c.launcher.play("gog:7", "gog:7", tasks[0]).error().code == app::ClientErrc::paused);
    CHECK_FALSE(fs::exists(marker));
    c.launcher.set_stopping({});

    const auto played = c.launcher.play("gog:7", "gog:7", tasks[0]);
    REQUIRE(played.has_value());
    CHECK(read_file(marker) == "a b|");  // potomek skończył przed powrotem `play`
    CHECK(played->ended_at >= played->started_at + 400);

    CHECK(c.launcher.upload_sessions().value() == 1);
    CHECK(c.launcher.upload_sessions().value() == 0);

    // Powtórzona sesja: przyjęta bez ponownego liczenia (C-9); koniec przed początkiem → 422.
    const api::PlaySessionsRequest again{
        {{played->session_id, "gog:7", played->started_at, played->ended_at}}};
    const auto rep =
        c.session.send({bhttp::verb::post, "/api/v1/me/sessions", api::to_json(again), std::nullopt});
    REQUIRE(rep.has_value());
    CHECK(api::parse_play_sessions_response(rep->body()).value().accepted ==
          std::vector<std::int64_t>{played->session_id});
    const api::PlaySessionsRequest bad{{{99, "gog:7", 2000, 1000}}};
    CHECK(c.session.send({bhttp::verb::post, "/api/v1/me/sessions", api::to_json(bad), std::nullopt})
              ->result() == bhttp::status::unprocessable_entity);
    const api::PlaySessionsRequest future{{{98, "gog:7", now_ms(), now_ms() + 3'600'000}}};
    CHECK(c.session.send({bhttp::verb::post, "/api/v1/me/sessions", api::to_json(future), std::nullopt})
              ->result() == bhttp::status::unprocessable_entity);

    // Czas gry liczony raz mimo powtórki.
    auto db = open_server_db(f);
    const auto seconds = db.query_text("SELECT playtime_s FROM user_game_stats").value();
    CHECK(db.query_text("SELECT game_id FROM user_game_stats").value() == std::to_string(game));
    CHECK(seconds == std::to_string((played->ended_at - played->started_at) / 1000));
}

TEST_CASE("Launcher: exe spoza manifestu, nie .exe, katalog spoza gry i junction odrzucone",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install(f, c, f.dir.path / "znacznik.txt");

    const auto rejected = [&](app::LaunchTask t) {
        const auto r = c.launcher.play("gog:7", "gog:7", t);
        return !r && r.error().code == app::ClientErrc::protocol;
    };
    CHECK(rejected({"x", "docs/readme.txt", "", "", true}));
    CHECK(rejected({"x", "bin/inny.exe", "", "", true}));
    CHECK(rejected({"x", "../Gra/bin/game.exe", "", "", true}));
    CHECK(rejected({"x", "bin/game.exe", "", "..", true}));
    CHECK(rejected({"x", "bin/game.exe", "", "C:/Windows", true}));

    // `bin` podmieniony na junction po instalacji: start odrzucony w chwili uruchomienia.
    fs::rename(c.game() / "bin", c.game() / "bin_prawdziwy");
    const std::string cmd = "mklink /J \"" + (c.game() / "bin").string() + "\" \"" +
                            (c.game() / "bin_prawdziwy").string() + "\" >nul";
    REQUIRE(std::system(cmd.c_str()) == 0);  // NOLINT(cert-env33-c): test tworzy junction narzędziem systemu
    CHECK(rejected({"x", "bin/game.exe", "", "", true}));
    fs::remove(c.game() / "bin");
}

TEST_CASE("Launcher: zadanie do GRAJ jak w GOG Galaxy (launcher, ukryte zadania gry)", "[fast][client]") {
    const auto hidden = [](const std::string& name, const std::string& path) {
        return boost::json::serialize(boost::json::object{
            {"name", name}, {"path", path}, {"category", "game"}, {"isHidden", true}, {"type", "FileTask"}});
    };
    const auto paths = [](const std::vector<app::LaunchTask>& ts) {
        std::vector<std::string> out;
        for (const auto& t : ts) {
            out.push_back(t.path);
        }
        return out;
    };
    // Wing Commander Prophecy 30th: widoczny launcher, dwie ukryte gry → launcher (wcześniej: ukryty
    // prophecy.exe).
    const std::string wcp = R"({"playTasks":[)" + task("Launcher", "Launcher.exe", "", true, "launcher") +
                            "," + hidden("Prophecy", "prophecy.exe") + "," +
                            hidden("Secret Ops", "Secret Ops\\secretops.exe") + "]}";
    CHECK(paths(app::play_tasks_of(wcp)) == std::vector<std::string>{"Launcher.exe"});

    // Wiedźmin 3: widoczny REDprelauncher, jedna ukryta gra → gra, launcher dalej na liście.
    const std::string w3 = R"({"playTasks":[)" +
                           task("Launcher", "REDprelauncher.exe", "", true, "launcher") + "," +
                           hidden("Gra", "bin\\x64\\witcher3.exe") + "]}";
    CHECK(paths(app::play_tasks_of(w3)) ==
          std::vector<std::string>{"bin/x64/witcher3.exe", "REDprelauncher.exe"});

    // Widoczna gra przed launcherem głównym; dokument i zadanie URL pominięte.
    const std::string both = R"({"playTasks":[)" + task("Launcher", "launch.exe", "", true, "launcher") +
                             "," + task("Gra", "game.exe", "", false) + "," +
                             task("Instrukcja", "manual.pdf", "", false, "document") +
                             R"(,{"type":"URLTask","link":"https://example.invalid","category":"game"}]})";
    CHECK(paths(app::play_tasks_of(both)) == std::vector<std::string>{"game.exe", "launch.exe"});

    // Same ukryte zadania: pierwsze bierzemy; zła treść = pusta lista.
    CHECK(paths(app::play_tasks_of(R"({"playTasks":[)" + hidden("Gra", "g.exe") + "]}")) ==
          std::vector<std::string>{"g.exe"});
    CHECK(app::play_tasks_of("nie json").empty());
}

TEST_CASE("Launcher 5c-35d: zadania .bat i .lnk jak EmustartNXT (skrot instalatora Galaxy)",
          "[fast][client]") {
    const std::string info = R"({"playTasks":[)" + task("Gra", "Launch Gra.lnk", "", true) + "," +
                             task("Wrapper", "run_GMDX.bat", "", false) + "," +
                             task("Instrukcja", "manual.pdf", "", false, "document") + "]}";
    const auto ts = app::play_tasks_of(info);
    REQUIRE(ts.size() == 2);
    CHECK(ts[0].path == "Launch Gra.lnk");
    CHECK(ts[1].path == "run_GMDX.bat");

    const std::vector<app::InnoReg> entries{
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\1207)",
         .name = "EXE",
         .data = R"({app}\Game\player.exe)"},
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\1207)",
         .name = "LAUNCHPARAM",
         .data = " xintro.avi x1.exe "},
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\1207\)",
         .name = "WORKINGDIR",
         .data = R"({app}\Game\)"},
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\1207)",
         .name = "EXE",
         .data = R"({app}\inny.exe)",
         .check = "Is32bit"},
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\99)",
         .name = "EXE",
         .data = R"({app}\obcy.exe)"},
    };
    const auto t = app::lnk_task(ts[0], entries, "1207");
    REQUIRE(t.has_value());
    CHECK(t->path == "Game/player.exe");
    CHECK(t->arguments == "xintro.avi x1.exe");
    CHECK(t->working_dir == "Game");
    CHECK(t->primary);
    CHECK_FALSE(app::lnk_task(ts[0], entries, "5").has_value());
    CHECK_FALSE(app::lnk_task(ts[0],
                              {{.root = "HKLM",
                                .subkey = R"(SOFTWARE\GOG.com\Games\5)",
                                .name = "EXE",
                                .data = R"(C:\Windows\x.exe)"}},
                              "5")
                    .has_value());
}

TEST_CASE("Launcher: plik z argumentow w katalogu gry - start z katalogu gry (jak EmuStart _args_in_root)",
          "[fast][client]") {
    const fs::path dir =
        fs::temp_directory_path() / ("es-args-root-" + std::to_string(std::random_device{}()));
    fs::remove_all(dir);
    fs::create_directories(dir / "DOSBOX");
    std::ofstream(dir / "dosbox_gra.conf") << "[sdl]";
    std::ofstream(dir / "DOSBOX" / "obok.conf") << "[sdl]";
    std::ofstream(dir / "obok.conf") << "[sdl]";
    CHECK(app::args_in_root(R"(-conf "dosbox_gra.conf" -noconsole -c "exit")", dir, dir / "DOSBOX"));
    CHECK_FALSE(app::args_in_root("-conf obok.conf", dir, dir / "DOSBOX"));  // jest obok programu
    CHECK_FALSE(app::args_in_root("-conf brak.conf -noconsole", dir, dir / "DOSBOX"));
    CHECK_FALSE(app::args_in_root("-conf ../dosbox_gra.conf", dir / "DOSBOX", dir / "DOSBOX"));
    CHECK_FALSE(app::args_in_root("", dir, dir / "DOSBOX"));
    fs::remove_all(dir);
}

TEST_CASE("Launcher 5c-42: lnk_task akceptuje Is64bit, task_key odróżnia warianty", "[fast][client]") {
    const app::LaunchTask stub{"Gra", "Gra.lnk", "", "", true};
    const std::vector<app::InnoReg> entries{
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\7)",
         .name = "EXE",
         .data = R"({app}\bin\x64\game.exe)",
         .check = "Is64bit"},
        {.root = "HKLM",
         .subkey = R"(SOFTWARE\GOG.com\Games\7)",
         .name = "EXE",
         .data = R"({app}\bin\x86\game.exe)",
         .check = "Is32bit"},
    };
    const auto t = app::lnk_task(stub, entries, "7");
    REQUIRE(t.has_value());
    CHECK(t->path == "bin/x64/game.exe");
    CHECK(app::Launcher::task_key({"DX11", "bin/x64/w3.exe", "", "", true}) == "bin/x64/w3.exe");
    CHECK(app::Launcher::task_key({"DX12", "bin/x64_dx12/w3.exe", "-dx12", "", false}) ==
          "bin/x64_dx12/w3.exe|-dx12");
}

TEST_CASE("Launcher 5c-43: goggame-.info ponad 1 MiB jest pomijany bez bledu", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    publish(f, {{"bin/game.exe", {"exe"}}}, "1");
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    // Plik goggame-7.info większy niż 1 MiB (kMaxScriptBytes) — musi zostać pominięty bez wczytywania.
    const std::string huge =
        std::string(std::size_t{1} << 20U, ' ') +
        R"({"gameId":"7","playTasks":[{"name":"Gra","path":"bin/game.exe","category":"game","isPrimary":true,"type":"FileTask"}]})";
    std::ofstream(c.game() / "goggame-7.info", std::ios::binary) << huge;
    const auto ts = c.launcher.tasks("gog:7");
    REQUIRE(ts.has_value());
    CHECK(ts->empty());
}
