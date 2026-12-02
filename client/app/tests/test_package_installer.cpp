// PackageInstaller przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.1). Pakiet `gog:7`
// publikuje drugie połączenie SQLite przez `ContentStore` (jak ingest na serwerze).
#include "package_fixture.hpp"

#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/client_db.hpp"

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

const std::string kPart1(100'000, 'A');
const std::string kPart2 = std::string(5000, 'B') + "koniec";
const std::string kReadme = "Czytaj mnie";
const std::string kConfig = "[ustawienia]";

// `bin/game.exe` (chunk bez kompresji + chunk zlib), `docs/readme.txt`, `empty.dat` (pusty), `config.ini`
// (`keep`).
void publish(Fixture& f) {
    es_cli_test::publish(f,
                         {{"bin/game.exe", {kPart1, kPart2}, true},
                          {"docs/readme.txt", {kReadme}},
                          {"empty.dat", {}},
                          {"config.ini", {kConfig}, false, true}},
                         "1");
}

struct Client {
    app::Session session;
    es::db::Database db;
    infra::ClientRoot root;
    app::PackageInstaller installer;
    infra::PackageStore store{db};

    explicit Client(Fixture& f)
        : session(enrolled(f), quick()),
          db(infra::open_client_db(f.dir.path / "klient" / "data" / "client.sqlite").value()),
          root(infra::ClientRoot::open(f.dir.path / "klient").value()),
          installer(session, db, root) {}

    fs::path game() const { return root.root / "games" / "Gra"; }
};

}  // namespace

TEST_CASE("Instalacja: pliki z chunkow, weryfikacja, deinstalacja zostawia keep", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);

    std::uint64_t last = 0;
    app::InstallOptions o;
    o.progress = [&](std::uint64_t done, std::uint64_t total) {
        CHECK(done <= total);
        last = done;
    };
    REQUIRE(c.installer.install("gog:7", "games/Gra", {}, o).has_value());
    CHECK(last == kPart1.size() + kPart2.size() + kReadme.size() + kConfig.size());
    CHECK(read_file(c.game() / "bin" / "game.exe") == kPart1 + kPart2);
    CHECK(read_file(c.game() / "docs" / "readme.txt") == kReadme);
    CHECK(fs::file_size(c.game() / "empty.dat") == 0);
    CHECK(c.store.find("gog:7").value()->state == "installed");
    CHECK(c.installer.verify("gog:7").value().empty());

    // Zmieniony plik wykrywa weryfikacja; zmieniony `keep` nie.
    std::ofstream(c.game() / "docs" / "readme.txt", std::ios::trunc) << "zmienione";
    std::ofstream(c.game() / "config.ini", std::ios::trunc) << "moje";
    CHECK(c.installer.verify("gog:7").value() == std::vector<std::string>{"docs/readme.txt"});

    REQUIRE(c.installer.uninstall("gog:7").has_value());
    CHECK_FALSE(fs::exists(c.game() / "bin"));
    CHECK(read_file(c.game() / "config.ini") == "moje");
    CHECK_FALSE(c.store.find("gog:7").value().has_value());

    CHECK(c.installer.install("gog:7", "../poza", {}).error().code == app::ClientErrc::protocol);
}

TEST_CASE("Instalacja: wstrzymanie i wznowienie, anulowanie usuwa pliki planu", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);

    // Wstrzymanie po pierwszym pliku: stan `installing`, gotowy plik zostaje.
    int chunks = 0;
    app::InstallOptions pause;
    pause.pause = [&] { return ++chunks > 3; };  // 3 chunki = game.exe (2) + pierwszy następnego pliku
    CHECK(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    CHECK(c.store.find("gog:7").value()->state == "installing");
    CHECK(read_file(c.game() / "bin" / "game.exe") == kPart1 + kPart2);

    REQUIRE(c.installer.install("gog:7", "games/Gra", {}).has_value());
    CHECK(c.installer.verify("gog:7").value().empty());

    // Anulowanie nowej instalacji w innym katalogu: pliki planu i wpis znikają.
    REQUIRE(c.installer.uninstall("gog:7").has_value());
    int n = 0;
    app::InstallOptions cancel;
    cancel.cancel = [&] { return ++n > 2; };
    CHECK(c.installer.install("gog:7", "games/Inna", {}, cancel).error().code == app::ClientErrc::cancelled);
    CHECK_FALSE(fs::exists(c.root.root / "games" / "Inna" / "bin" / "game.exe"));
    CHECK_FALSE(c.store.find("gog:7").value().has_value());
}
