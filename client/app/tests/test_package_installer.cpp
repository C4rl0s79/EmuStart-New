// PackageInstaller przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.1). Pakiet `gog:7`
// publikuje drugie połączenie SQLite przez `ContentStore` (jak ingest na serwerze).
#include "package_fixture.hpp"

#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/process.hpp"
#include "es/common/path.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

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
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}, o));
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

    REQUIRE_OK(c.installer.uninstall("gog:7"));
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
    std::atomic<int> chunks{0};
    app::InstallOptions pause;
    pause.workers = 1;                           // kolejność chunków jak w opisie poniżej
    pause.pause = [&] { return ++chunks > 3; };  // 3 chunki = game.exe (2) + pierwszy następnego pliku
    CHECK(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    CHECK(c.store.find("gog:7").value()->state == "installing");
    CHECK(c.store.unfinished().value() == std::vector<std::string>{"gog:7"});
    CHECK(read_file(c.game() / "bin" / "game.exe") == kPart1 + kPart2);

    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    CHECK(c.store.unfinished().value().empty());
    CHECK(c.installer.verify("gog:7").value().empty());

    // Sprawdzanie zainstalowanej gry: postęp do końca, a ANULUJ przerywa bez zmiany plików.
    std::uint64_t seen = 0;
    std::uint64_t all = 0;
    app::InstallOptions watch;
    watch.progress = [&](std::uint64_t done, std::uint64_t total) {
        seen = done;
        all = total;
    };
    CHECK(c.installer.verify("gog:7", watch).value().empty());
    CHECK(all > 0);
    CHECK(seen == all);
    watch.cancel = [] { return true; };
    CHECK(c.installer.verify("gog:7", watch).error().code == app::ClientErrc::cancelled);
    CHECK(c.installer.verify("gog:7").value().empty());

    // Anulowanie nowej instalacji w innym katalogu: pliki planu i wpis znikają.
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    std::atomic<int> n{0};
    app::InstallOptions cancel;
    cancel.cancel = [&] { return ++n > 2; };
    CHECK(c.installer.install("gog:7", "games/Inna", {}, cancel).error().code == app::ClientErrc::cancelled);
    CHECK_FALSE(fs::exists(c.root.root / "games" / "Inna" / "bin" / "game.exe"));
    CHECK_FALSE(fs::exists(c.root.root / "games" / "Inna"));  // 5c-17: puste katalogi też znikają
    CHECK_FALSE(c.store.find("gog:7").value().has_value());

    // Katalog z cudzym plikiem zostaje (tylko puste są usuwane).
    fs::create_directories(c.root.root / "games" / "Moje" / "bin");
    std::ofstream(c.root.root / "games" / "Moje" / "bin" / "zapis.sav", std::ios::binary) << "moje";
    n = 0;
    CHECK(c.installer.install("gog:7", "games/Moje", {}, cancel).error().code == app::ClientErrc::cancelled);
    CHECK(read_file(c.root.root / "games" / "Moje" / "bin" / "zapis.sav") == "moje");
}

namespace {

// Plik z wieloma chunkami o różnej treści (pula pobierania i bitmapa).
std::vector<std::string> pieces(int n, std::size_t size) {
    std::vector<std::string> out;
    for (int i = 0; i < n; ++i) {
        out.emplace_back(size, static_cast<char>('a' + i % 26));
        out.back() += std::to_string(i);
    }
    return out;
}

std::string joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const auto& p : parts) {
        out += p;
    }
    return out;
}

}  // namespace

TEST_CASE("Pula pobierania: chunki pliku w wielu watkach, postep do konca", "[fast][client]") {
    Fixture f;
    const auto parts = pieces(40, 20'000);
    es_cli_test::publish(f, {{"big.bin", parts, true}}, "1");
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    std::atomic<int> fetched{0};
    std::uint64_t last = 0;
    app::InstallOptions o;
    o.workers = 6;
    o.fetched = [&](std::uint64_t) { ++fetched; };
    o.progress = [&](std::uint64_t done, std::uint64_t total) {
        CHECK(done >= last);  // pod blokadą: postęp nie cofa się
        last = done;
        CHECK(done <= total);
    };
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}, o));
    CHECK(fetched == 40);
    CHECK(last == joined(parts).size());
    CHECK(read_file(c.game() / "big.bin") == joined(parts));
}

TEST_CASE("Bitmapa chunkow: wznowienie w srodku pliku pobiera tylko brakujace, zly chunk ponownie",
          "[fast][client]") {
    Fixture f;
    const auto parts = pieces(30, 10'000);
    es_cli_test::publish(f, {{"big.bin", parts}}, "1");
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);

    // Pauza po 12 chunkach (jeden wątek: dokładnie chunki 0–11 w bitmapie).
    std::atomic<int> seen{0};
    app::InstallOptions first;
    first.workers = 1;
    first.pause = [&] { return ++seen > 12; };
    CHECK(c.installer.install("gog:7", "games/Gra", {}, first).error().code == app::ClientErrc::paused);
    const fs::path part = c.game() / "big.bin.es-part";
    REQUIRE(fs::exists(part));

    // Zepsuty bajt w chunku 3 (w bitmapie): przy wznowieniu SHA-256 z pliku się nie zgadza → pobrany
    // ponownie.
    {
        std::fstream io(part, std::ios::in | std::ios::out | std::ios::binary);
        io.seekp(static_cast<std::streamoff>(3 * parts[0].size() + 5));
        io.put('Z');
    }
    std::atomic<int> fetched{0};
    app::InstallOptions second;
    second.workers = 4;
    second.fetched = [&](std::uint64_t) { ++fetched; };
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}, second));
    CHECK(fetched == 30 - 12 + 1);  // brakujące 18 + zepsuty
    CHECK(read_file(c.game() / "big.bin") == joined(parts));
    CHECK(c.installer.verify("gog:7").value().empty());
}

TEST_CASE("Session: zadania z wielu watkow naraz", "[fast][client]") {
    Fixture f;
    app::Session session(enrolled(f), quick());
    std::atomic<int> ok{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 5; ++i) {
                const auto r = session.send({bhttp::verb::get, "/api/v1/library", {}, std::nullopt});
                if (r && r->result() == bhttp::status::ok) {
                    ++ok;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    CHECK(ok == 40);
}

namespace {

void junction(const fs::path& link, const fs::path& target) {
    const std::string cmd = "mklink /J \"" + link.string() + "\" \"" + target.string() + "\" >nul";
    REQUIRE(std::system(cmd.c_str()) == 0);  // NOLINT(cert-env33-c): test tworzy junction narzędziem systemu
}

// Obcy katalog poza korzeniem klienta z jednym plikiem, który nie może się zmienić.
fs::path outside(Fixture& f) {
    const fs::path dir = f.dir.path / "poza";
    fs::create_directories(dir);
    std::ofstream(dir / "readme.txt", std::ios::binary) << "obce";
    return dir;
}

void publish_v2(Fixture& f) {
    es_cli_test::publish(f,
                         {{"bin/game.exe", {kPart1, kPart2}, true},
                          {"docs/readme.txt", {"Czytaj mnie, wersja 2"}},
                          {"empty.dat", {}},
                          {"config.ini", {kConfig}, false, true}},
                         "2");
}

}  // namespace

TEST_CASE(
    "R4-07: junction jako katalog gry i w srodku gry - instalacja, aktualizacja, deinstalacja odmawiaja",
    "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    const fs::path out = outside(f);

    // (a) Katalog gry to junction poza korzeń: instalacja odmawia, nic nie powstaje poza korzeniem.
    fs::create_directories(c.game().parent_path());
    junction(c.game(), out);
    CHECK(c.installer.install("gog:7", "games/Gra", {}).error().code == app::ClientErrc::disk);
    CHECK_FALSE(fs::exists(out / "bin"));
    CHECK(read_file(out / "readme.txt") == "obce");
    fs::remove(c.game());  // sam junction, nie cel
    REQUIRE(c.store.remove("gog:7").has_value());

    // (b) Po instalacji gra podmienia `docs` na junction poza korzeń.
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    fs::remove_all(c.game() / "docs");
    junction(c.game() / "docs", out);
    CHECK(c.installer.verify("gog:7").value() ==
          std::vector<std::string>{"docs/readme.txt"});  // nie czyta obcego
    publish_v2(f);
    CHECK(c.installer.update("gog:7").error().code == app::ClientErrc::disk);
    CHECK(read_file(out / "readme.txt") == "obce");
    CHECK(c.installer.uninstall("gog:7").error().code == app::ClientErrc::disk);
    CHECK(read_file(out / "readme.txt") == "obce");
    CHECK(fs::exists(c.game() / "bin" / "game.exe"));  // odmowa przed usunięciem czegokolwiek
    fs::remove(c.game() / "docs");
}

TEST_CASE("R4-13: .es-new jako junction - aktualizacja odmawia, cel nietkniety", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    const fs::path out = outside(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    publish_v2(f);
    junction(c.game() / "docs" / "readme.txt.es-new", out);
    CHECK(c.installer.update("gog:7").error().code == app::ClientErrc::disk);
    CHECK(read_file(out / "readme.txt") == "obce");
    CHECK(read_file(c.game() / "docs" / "readme.txt") == kReadme);
    fs::remove(c.game() / "docs" / "readme.txt.es-new");
}

TEST_CASE("R4-01: zly chunk z serwera - 3 pobrania z odstepem, potem blad, plik nie powstaje",
          "[fast][client]") {
    Fixture f;
    publish(f);
    // Chunk `readme.txt` w magazynie serwera z tą samą długością, inną treścią (serwer nie liczy SHA przy
    // wysyłce; sprawdza klient).
    bool corrupted = false;
    for (const auto& e : fs::recursive_directory_iterator(f.dir.path / "server" / "store")) {
        if (e.is_regular_file() && read_file(e.path()) == kReadme) {
            std::ofstream(e.path(), std::ios::binary | std::ios::trunc) << "Czytaj mniE";
            corrupted = true;
        }
    }
    REQUIRE(corrupted);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    std::atomic<int> readme_fetches{0};
    app::InstallOptions o;
    o.fetched = [&](std::uint64_t bytes) {
        if (bytes == kReadme.size()) {
            readme_fetches.fetch_add(1);
        }
    };
    const auto start = std::chrono::steady_clock::now();
    CHECK(c.installer.install("gog:7", "games/Gra", {}, o).error().code == app::ClientErrc::protocol);
    CHECK(readme_fetches.load() == 3);
    CHECK(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(600));  // 0,2 s + 0,4 s
    CHECK_FALSE(fs::exists(c.game() / "docs" / "readme.txt"));
}

TEST_CASE("Etap 5-0: chunk ponad 16 MiB przez domyslne opcje sesji", "[fast][client]") {
    Fixture f;
    const std::string big(std::size_t{17} << 20U, 'z');  // bez kompresji: odpowiedź ma 17 MiB
    es_cli_test::publish(f, {{"duzy.bin", {big}}}, "1");
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    CHECK(fs::file_size(c.game() / "duzy.bin") == big.size());
}

TEST_CASE("5c-41 AUD-02: blad relocate cofa przeniesione pliki do starego katalogu", "[fast][client]") {
    Fixture f;
    es_cli_test::publish(f, {{"a.txt", {"aaa"}}, {"b.txt", {"bbb"}}}, "1");
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    // Katalog o nazwie docelowego pliku `b.txt` zablokuje `fs::rename` drugiego pliku.
    const fs::path blocker = c.root.root / "extras" / "Gra" / "b.txt";
    fs::create_directories(blocker);
    std::ofstream(blocker / "zajety.tmp", std::ios::binary) << "x";
    CHECK_FALSE(c.installer.relocate("gog:7", "extras/Gra").has_value());
    CHECK(fs::exists(c.game() / "a.txt"));  // pierwszy plik wrócił na miejsce
    CHECK(fs::exists(c.game() / "b.txt"));
    CHECK_FALSE(fs::exists(c.root.root / "extras" / "Gra" / "a.txt"));
}

TEST_CASE("5c-43: uninstall usuwa plik z atrybutem FILE_ATTRIBUTE_READONLY", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    const fs::path ro = c.game() / "docs" / "readme.txt";
    REQUIRE(SetFileAttributesW(ro.c_str(), FILE_ATTRIBUTE_READONLY) != 0);
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    CHECK_FALSE(fs::exists(ro));
}

TEST_CASE("Audyt Etapu 5: update usuwa plik z atrybutem FILE_ATTRIBUTE_READONLY", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    const fs::path ro = c.game() / "docs" / "readme.txt";
    REQUIRE(SetFileAttributesW(ro.c_str(), FILE_ATTRIBUTE_READONLY) != 0);
    es_cli_test::publish(f, {{"bin/game.exe", {"nowa"}}}, "2");
    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK_FALSE(fs::exists(ro));
}

TEST_CASE("8-106: wznowienie w folderze poczatku i usuniecie przerwanej instalacji", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    std::atomic<int> chunks{0};
    app::InstallOptions pause;
    pause.workers = 1;
    pause.pause = [&] { return ++chunks > 3; };
    REQUIRE(c.installer.install("gog:7", "", {}, pause).error().code == app::ClientErrc::paused);
    REQUIRE(fs::exists(c.game() / "bin" / "game.exe"));
    // Zmiana folderu gier w trakcie nie przenosi zaczętej instalacji.
    REQUIRE(infra::UpdateStore(c.db).set_setting("dir.games", "inne").has_value());
    REQUIRE_OK(c.installer.install("gog:7", "", {}));
    CHECK(c.store.find("gog:7").value()->rel_dir == "games/Gra");
    CHECK_FALSE(fs::exists(c.root.root / "inne"));

    // Usunięcie przerwanej instalacji.
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    fs::remove_all(c.game());  // zostaje `config.ini` (`keep`)
    chunks = 0;
    REQUIRE(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    REQUIRE(fs::exists(c.game() / "bin" / "game.exe"));
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    CHECK_FALSE(fs::exists(c.game() / "bin"));
    CHECK_FALSE(c.store.find("gog:7").value().has_value());

    // Gra była w folderze wcześniej: jej pliki zostają.
    fs::create_directories(c.game() / "docs");
    std::ofstream(c.game() / "docs" / "readme.txt", std::ios::binary) << kReadme;
    chunks = 0;
    REQUIRE(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    CHECK(read_file(c.game() / "docs" / "readme.txt") == kReadme);
}

TEST_CASE("8-118: przerwana instalacja po zmianie wersji na serwerze usuwa swoje pliki", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    std::atomic<int> chunks{0};
    app::InstallOptions pause;
    pause.workers = 1;
    pause.pause = [&] { return ++chunks > 3; };
    REQUIRE(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    REQUIRE(fs::exists(c.game() / "bin" / "game.exe"));
    es_cli_test::publish(
        f, {{"bin/game.exe", {kPart1, kPart2}, true}, {"nowy.dat", {std::string(5000, 'N')}}}, "2");
    pause.pause = [] { return true; };
    REQUIRE(c.installer.install("gog:7", "games/Gra", {}, pause).error().code == app::ClientErrc::paused);
    REQUIRE(fs::exists(c.game() / "bin" / "game.exe"));
    REQUIRE_OK(c.installer.uninstall("gog:7"));
    CHECK_FALSE(fs::exists(c.game() / "bin"));
    CHECK_FALSE(fs::exists(c.game() / "docs"));
}

TEST_CASE("8-106: dzialajacy program z folderu gry wstrzymuje odinstalowanie", "[fast][client]") {
    Fixture f;
    publish(f);
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    const fs::path copy = c.game() / "dziala.exe";
    std::wstring system(MAX_PATH, L'\0');
    system.resize(GetSystemDirectoryW(system.data(), MAX_PATH));
    fs::copy_file(fs::path(system) / "cmd.exe", copy);
    auto running = infra::GameProcess::start(copy, {L"/c", L"ping -n 60 127.0.0.1"}, c.game());
    REQUIRE(running.has_value());
    const auto refused = c.installer.uninstall("gog:7");
    const bool alive = !running->wait(std::chrono::milliseconds(0)).value();
    running->terminate();
    REQUIRE(running->wait(std::chrono::seconds(20)).value());
    REQUIRE(alive);      // inaczej test nie sprawdza niczego
    std::error_code ec;  // ramdysk nie podaje pełnej nazwy
    INFO("folder gry: " << es::common::utf8_of(c.game())
                        << ", pełny: " << es::common::utf8_of(fs::weakly_canonical(c.game(), ec)));
    REQUIRE_FALSE(refused.has_value());
    CHECK(fs::exists(c.game() / "bin" / "game.exe"));
    CHECK(c.store.find("gog:7").value()->state == "installed");
}
