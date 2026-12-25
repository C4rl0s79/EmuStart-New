// 6c-5: zapisy gier GOG osobno dla gracza i na każdym jego komputerze.
#include "package_fixture.hpp"

#include "es/cli/app/gog_saves.hpp"
#include "es/cli/app/launcher.hpp"
#include "es/cli/infra/client_db.hpp"

#include <algorithm>
#include <filesystem>
#include <string>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}
std::string text(const fs::path& file) {
    return fs::exists(file) ? read_file(file) : "-";
}

app::ScriptFolders folders(const fs::path& d) {
    app::ScriptFolders f;
    f.app = d / "gry" / "Gra";
    f.profile = d / "ja";
    f.documents = d / "ja" / "Documents";
    f.app_data = d / "ja" / "AppData" / "Roaming";
    f.local_app_data = d / "ja" / "AppData" / "Local";
    f.public_documents = d / "public" / "Documents";
    f.program_data = d / "pd";
    f.saved_games = d / "ja" / "Saved Games";
    f.user_name = "ja";
    return f;
}

struct Game {
    Dir dir;
    es::manifest::EsManifest files;
    app::GogSaves g;

    explicit Game(const std::string& rules) {
        for (const auto& [path, body] : {std::pair<std::string, std::string>{"data/SLOT.DAT", "fabryczny"}}) {
            es::manifest::File f;
            f.path = path;
            f.size = body.size();
            f.sha256 = es::crypto::sha256(body);
            files.files.push_back(f);
            put(dir.path / "gry" / "Gra" / path, body);
        }
        g.root = dir.path / "klient";
        g.product = "7";
        g.game = dir.path / "gry" / "Gra";
        g.files = &files;
        g.sets = app::gog_save_rules(R"({"7":[{"title":"Gra","saves":[)" + rules + "]}]}", "7", "Gra",
                                     folders(dir.path))
                     .sets;
    }
    [[nodiscard]] fs::path bundle(const std::string& who) const {
        return app::SaveSync::dir_of(g.root, {who, "gog", "_", "7"});
    }
    // Zmiana gracza przed grą, jak w `Launcher::play` bez serwera.
    void sit(const std::string& who) {
        REQUIRE(app::collect_gog_saves(g, who).has_value());
        REQUIRE(app::place_gog_saves(g, who).has_value());
    }
};

}  // namespace

TEST_CASE("6c-5: reguly - symbole, kilka wpisow, foldery systemowe nigdy w calosci", "[fast][client]") {
    const auto f = folders("C:/x");
    const auto sets = [&](const std::string& rule) {
        return app::gog_save_rules(R"({"7":[{"title":"A","saves":[")" + rule + "\"]}]}", "7", "A", f).sets;
    };
    REQUIRE(sets("<winDocuments>/Gra/*.sav").size() == 1);
    CHECK(sets("<winDocuments>/Gra/*.sav")[0].folder == fs::path("C:/x/ja/Documents/Gra"));
    CHECK(sets("<winDocuments>/Gra/*.sav")[0].pattern == std::vector<std::string>{"*.sav"});
    CHECK(sets("<base>/save/<storeUserId>/a.dat")[0].pattern == std::vector<std::string>{"*", "a.dat"});
    CHECK(sets("<winDocuments>/*.sav").size() == 1);
    for (const char* bad :
         {"<base>", "<base>/*", "<base>/**", "<root>/*", "<winDocuments>", "<winDocuments>/**",
          "<winDocuments>/*.*", "<winDocuments>/My Games", "<winDocuments>/My Games/*", "<home>/AppData",
          "<home>/AppData/LocalLow", "<home>/Documents", "<winDir>/x", "<base>/../inna", "C:/", "C:/*",
          "wzgledna/x", "<base"}) {
        INFO(bad);
        CHECK(sets(bad).empty());
    }
    const std::string two =
        R"({"7":[{"title":"Gra: Jeden","saves":["<base>/a"]},{"title":"Gra Dwa","saves":["<base>/b"]}]})";
    CHECK(app::gog_save_rules(two, "7", "GRA - dwa", f).sets.at(0).pattern == std::vector<std::string>{"b"});
    CHECK(app::gog_save_rules(two, "7", "Inna", f).sets.empty());
    CHECK(app::gog_save_rules("zepsute", "7", "Gra", f).sets.empty());
    CHECK(app::gog_save_rules(two, "7", "Inna", f, "C:/x/zapisy").sets.size() == 1);
    CHECK(app::gog_save_rules(two, "7", "Inna", f, "C:/x/ja/Documents").sets.empty());
}

TEST_CASE("6c-5: dwoch graczy na jednym komputerze, plik instalatora nie jest postepem", "[fast][client]") {
    Game t(R"("<base>/data/*.DAT","<winDocuments>/Gra")");
    REQUIRE(t.g.sets.size() == 2);
    const fs::path slot = t.g.game / "data" / "SLOT.DAT";
    const fs::path save = t.dir.path / "ja" / "Documents" / "Gra" / "1.sav";
    const std::string in_bundle = t.g.sets[0].id + "/SLOT.DAT";

    // Ala: istniejący zapis jest jej, plik instalatora nie trafia do paczki.
    put(save, "ala 1");
    t.sit("ala");
    CHECK(text(t.bundle("ala") / t.g.sets[1].id / "Gra" / "1.sav") == "ala 1");
    CHECK_FALSE(fs::exists(t.bundle("ala") / in_bundle));
    put(slot, "ala gra");
    REQUIRE(app::collect_gog_saves(t.g, "ala").has_value());
    CHECK(text(t.bundle("ala") / in_bundle) == "ala gra");

    // Ola zaczyna od początku: plik instalatora wraca do pierwotnej treści.
    t.sit("ola");
    CHECK(text(slot) == "fabryczny");
    CHECK_FALSE(fs::exists(save));
    put(save, "ola 1");
    // Gra poza programem po grze Oli dalej należy do Oli, choć następna siada Ala.
    t.sit("ala");
    CHECK(text(t.bundle("ola") / t.g.sets[1].id / "Gra" / "1.sav") == "ola 1");
    CHECK(text(slot) == "ala gra");
    CHECK(text(save) == "ala 1");

    // Naprawa albo ponowna instalacja kładzie plik fabryczny: zapis Ali wygrywa.
    put(slot, "fabryczny");
    t.sit("ala");
    CHECK(text(slot) == "ala gra");

    // Usunięty jeden z dwóch zapisów znika, pusty folder nie kasuje niczego.
    put(save.parent_path() / "2.sav", "ala 2");
    t.sit("ala");
    fs::remove(save.parent_path() / "2.sav");
    t.sit("ala");
    CHECK_FALSE(fs::exists(save.parent_path() / "2.sav"));
    fs::remove_all(save.parent_path());
    t.sit("ala");
    CHECK(text(save) == "ala 1");
}

TEST_CASE("6c-5: z paczki wchodzi tylko to, co obejmuje regula, nigdy program", "[fast][client]") {
    Game t(R"("<winDocuments>/Gra")");
    const fs::path docs = t.dir.path / "ja" / "Documents";
    const std::string id = t.g.sets.at(0).id;
    put(t.bundle("ala") / id / "Gra" / "a.sav", "dobry");
    put(t.bundle("ala") / id / "Gra" / "b.EXE", "program");
    put(t.bundle("ala") / id / "Inna" / "c.sav", "obok");
    put(t.bundle("ala") / "sobcy" / "Gra" / "d.sav", "bez reguly");
    put(docs / "Gra" / "wtyczka.dll", "gracza");
    REQUIRE(app::place_gog_saves(t.g, "ala").has_value());
    CHECK(text(docs / "Gra" / "a.sav") == "dobry");
    CHECK_FALSE(fs::exists(docs / "Gra" / "b.EXE"));
    CHECK_FALSE(fs::exists(docs / "Inna"));
    CHECK(text(docs / "Gra" / "wtyczka.dll") == "gracza");
}

TEST_CASE("6c-5: przerwana podmiana konczy sie z paczki, uszkodzony dziennik nic nie rusza",
          "[fast][client]") {
    Game t(R"("<winDocuments>/Gra")");
    const fs::path save = t.dir.path / "ja" / "Documents" / "Gra" / "1.sav";
    put(save, "ala 1");
    t.sit("ala");
    const fs::path journal = t.g.root / "data" / "zapisy-gog" / "7.json";
    put(journal, R"({"account":"ala","placing":true,"files":{}})");
    put(save, "polowa");
    REQUIRE(app::collect_gog_saves(t.g, "ola").has_value());
    CHECK(text(save) == "ala 1");
    CHECK(text(t.bundle("ala") / t.g.sets[0].id / "Gra" / "1.sav") == "ala 1");

    put(journal, "zepsuty");
    CHECK_FALSE(app::collect_gog_saves(t.g, "ola").has_value());
    CHECK(text(save) == "ala 1");
    CHECK_FALSE(fs::exists(t.bundle("ola")));
}

TEST_CASE("6c-5: zapis gry GOG idzie na serwer i wchodzi na drugim komputerze", "[fast][client]") {
    Fixture f;
    struct Client {
        app::Session session;
        es::db::Database db;
        infra::ClientRoot root;
        app::PackageInstaller installer;
        app::Launcher launcher;
        Client(Fixture& f, const fs::path& dir)
            : session(enrolled(f), quick()),
              db((fs::create_directories(dir / "data"),
                  infra::open_client_db(dir / "data" / "client.sqlite").value())),
              root(infra::ClientRoot::open(dir).value()),
              installer(session, db, root),
              launcher(session, installer, db) {
            launcher.set_gog_saves(
                [] { return std::string(R"({"7":[{"title":"Gra","saves":["<base>/save"]}]})"); });
            REQUIRE_OK(installer.install("gog:7", "games/Gra", {}));
        }
        [[nodiscard]] fs::path game() const { return root.root / "games" / "Gra"; }
    };
    const std::string probe = read_file(ES_LAUNCH_PROBE);
    publish(f, {{"bin/game.exe", {probe}}, {"goggame-7.info", {"{}"}}, {"save/slot.dat", {"fabryczny"}}},
            "1");
    Client first(f, f.dir.path / "jeden");
    // Program testowy zapisuje plik o podanej ścieżce: to jest zapis gry.
    const app::LaunchTask task{"Gra", "bin/game.exe",
                               "\"" + (first.game() / "save" / "gracz.sav").string() + "\" \"a b\"", "",
                               true};
    REQUIRE_OK(first.launcher.play("gog:7", "gog:7", task, "Gra"));
    put(first.game() / "save" / "slot.dat", "postep");
    REQUIRE_OK(first.launcher.play("gog:7", "gog:7", task, "Gra"));

    Client second(f, f.dir.path / "dwa");
    const app::LaunchTask there{"Gra", "bin/game.exe", "\"" + (f.dir.path / "znacznik.txt").string() + "\" x",
                                "", true};
    const auto played = second.launcher.play("gog:7", "gog:7", there, "Gra");
    REQUIRE_OK(played);
    CHECK_FALSE(played->save_conflict.has_value());  // sam plik instalatora nie jest konfliktem
    CHECK(read_file(second.game() / "save" / "gracz.sav") == "a b|");
    CHECK(read_file(second.game() / "save" / "slot.dat") == "postep");

    // Bez reguły gra działa, a gracz dostaje wyjaśnienie.
    std::string said;
    REQUIRE_OK(
        second.launcher.play("gog:7", "gog:7", there, "Gra", {}, [&](const std::string& s) { said = s; }));
    CHECK(said.empty());
    second.launcher.set_gog_saves([] { return std::string("{}"); });
    CHECK(second.launcher.gog_saves_unknown("gog:7", "Gra"));
    REQUIRE_OK(
        second.launcher.play("gog:7", "gog:7", there, "Gra", {}, [&](const std::string& s) { said = s; }));
    CHECK(said.contains("nie zna miejsca"));
}
