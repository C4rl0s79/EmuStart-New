// Aktualizacje klienta przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.3).
#include "package_fixture.hpp"

#include "es/cli/app/package_installer.hpp"
#include "es/cli/app/update_scheduler.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/crypto/hex.hpp"

#include <windows.h>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

const std::string kBig(100'000, 'A');  // pierwszy chunk `game.exe`, wspólny dla obu wersji

std::vector<TestFile> v1() {
    return {{"bin/game.exe", {kBig, "stary koniec"}},
            {"docs/readme.txt", {"czytaj"}},
            {"old.txt", {"do usunięcia"}},
            {"Data/Case.txt", {"wielkość liter"}},
            {"config.ini", {"[domyślne]"}, false, true}};
}

std::vector<TestFile> v2() {
    return {{"bin/game.exe", {kBig, "nowy koniec"}, true},
            {"docs/readme.txt", {"czytaj"}},
            {"new.txt", {"nowy plik"}},
            {"data/case.txt", {"wielkość liter"}},
            {"config.ini", {"[nowe domyślne]"}, false, true}};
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

    [[nodiscard]] fs::path game() const { return root.root / "games" / "Gra"; }
};

// Nazwy wpisów katalogu dokładnie jak na dysku (wielkość liter).
std::vector<std::string> names(const fs::path& dir) {
    std::vector<std::string> out;
    for (const auto& e : fs::directory_iterator(dir)) {
        out.push_back(e.path().filename().string());
    }
    std::ranges::sort(out);
    return out;
}

// Chunk na serwerze zastąpiony śmieciami: klient, który go pobierze, odrzuci go (verify_chunk).
void corrupt_on_server(Fixture& f, const std::string& piece) {
    auto db = open_server_db(f);
    es::srv::infra::ContentStore store(f.dir.path / "server" / "store", db);
    const auto found = store.find_chunk(es::crypto::sha256(piece)).value();
    REQUIRE(found.has_value());
    std::ofstream(found->path, std::ios::binary | std::ios::trunc) << std::string(found->csize, 'X');
}

void install_v1(Fixture& f, Client& c) {
    publish(f, v1(), "1");
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}));
    std::ofstream(c.game() / "config.ini", std::ios::trunc) << "moje";  // użytkownik zmienił konfigurację
}

}  // namespace

TEST_CASE("Aktualizacja: zmiana, nowy, usuniety, wielkosc liter, keep i chunk z dysku", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    const auto before = c.store.find("gog:7").value()->index_sha256;

    CHECK(c.installer.check().value().changed.empty());
    publish(f, v2(), "2");
    corrupt_on_server(f, kBig);  // wspólny chunk musi przyjść z dysku, nie z serwera
    const auto checked = c.installer.check().value();
    REQUIRE(checked.changed.size() == 1);
    CHECK(checked.changed.front().package == "gog:7");

    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK(read_file(c.game() / "bin" / "game.exe") == kBig + "nowy koniec");
    CHECK(read_file(c.game() / "new.txt") == "nowy plik");
    CHECK_FALSE(fs::exists(c.game() / "old.txt"));
    CHECK(names(c.game()) == std::vector<std::string>{"bin", "config.ini", "data", "docs", "new.txt"});
    CHECK(names(c.game() / "data") == std::vector<std::string>{"case.txt"});
    CHECK(read_file(c.game() / "config.ini") == "moje");
    CHECK_FALSE(fs::exists(c.game() / "bin" / "game.exe.es-new"));
    CHECK(c.installer.verify("gog:7").value().empty());
    CHECK(c.store.find("gog:7").value()->index_sha256 != before);
    CHECK(c.installer.check().value().changed.empty());
    CHECK(c.installer.update("gog:7").has_value());  // już bieżąca: nic
}

TEST_CASE("Aktualizacja: plik zablokowany przy podmianie, recover() konczy z dziennika", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");

    // Uruchomiona gra trzyma plik bez współdzielenia usuwania: podmiana się nie uda, dziennik zostaje.
    const fs::path exe = c.game() / "bin" / "game.exe";
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);  // NOLINT(performance-no-int-to-ptr)
    CHECK(c.installer.update("gog:7").error().code == app::ClientErrc::disk);
    CloseHandle(h);
    CHECK(read_file(exe) == kBig + "stary koniec");

    REQUIRE(c.installer.recover().has_value());
    CHECK(read_file(exe) == kBig + "nowy koniec");
    CHECK_FALSE(fs::exists(c.game() / "old.txt"));
    CHECK(c.installer.verify("gog:7").value().empty());
    CHECK(c.installer.check().value().changed.empty());
    REQUIRE(c.installer.recover().has_value());  // nic do zrobienia
}

namespace {

// Zajęty plik zatrzymuje podmianę: dziennik i pliki `.es-new` zostają.
HANDLE hold(const fs::path& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);  // NOLINT(performance-no-int-to-ptr)
    return h;
}

}  // namespace

TEST_CASE("8-97: ponowna proba po zajetym pliku nie psuje przygotowanych plikow", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");
    const fs::path exe = c.game() / "bin" / "game.exe";
    HANDLE h = hold(exe);
    CHECK_FALSE(c.installer.update("gog:7").has_value());
    // Druga próba przerwana w połowie: dawniej zaczynała te same pliki od zera i zostawiała je niepełne.
    int seen = 0;
    app::InstallOptions half;
    half.pause = [&] { return ++seen > 1; };
    half.workers = 1;
    CHECK_FALSE(c.installer.update("gog:7", half).has_value());
    CloseHandle(h);
    REQUIRE_OK(c.installer.recover());
    CHECK(c.installer.verify("gog:7").value().empty());
    if (c.installer.check().value().changed.empty()) {
        CHECK(read_file(exe) == kBig + "nowy koniec");
    } else {
        CHECK(read_file(exe) == kBig + "stary koniec");
    }
}

TEST_CASE("8-97: niepelny albo brakujacy przygotowany plik nie wchodzi do gry", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");
    const fs::path exe = c.game() / "bin" / "game.exe";
    HANDLE h = hold(exe);
    CHECK_FALSE(c.installer.update("gog:7").has_value());
    CloseHandle(h);
    const fs::path ready = c.game() / "bin" / "game.exe.es-new";
    REQUIRE(fs::exists(ready));
    SECTION("niepelny") {
        fs::resize_file(ready, 10);
    }
    SECTION("brakujacy") {
        fs::remove(ready);
    }
    REQUIRE_OK(c.installer.recover());
    CHECK(read_file(exe) == kBig + "stary koniec");
    CHECK(c.installer.check().value().changed.size() == 1);  // nie udaje nowej wersji
    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK(read_file(exe) == kBig + "nowy koniec");
    CHECK_FALSE(fs::exists(ready));
    CHECK(c.installer.verify("gog:7").value().empty());
    CHECK(c.installer.check().value().changed.empty());
}

TEST_CASE("8-97: zaczeta podmiana konczy sie przed nastepna wersja", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");
    const fs::path exe = c.game() / "bin" / "game.exe";
    HANDLE h = hold(exe);
    CHECK_FALSE(c.installer.update("gog:7").has_value());
    CloseHandle(h);
    publish(f, {{"bin/game.exe", {kBig, "trzeci koniec"}, true}}, "3");
    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK(read_file(exe) == kBig + "trzeci koniec");
    CHECK_FALSE(fs::exists(c.game() / "new.txt"));  // plik tylko z wersji 2
    CHECK(c.installer.check().value().changed.empty());
    CHECK(c.store.update_jobs().value().empty());
}

TEST_CASE("8-97: podmiana pliku tylko do odczytu i sprzatanie resztek", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");
    const fs::path exe = c.game() / "bin" / "game.exe";
    REQUIRE(SetFileAttributesW(exe.c_str(), FILE_ATTRIBUTE_READONLY) != 0);
    const fs::path left = c.game() / "docs" / "readme.txt.es-new";
    std::ofstream(left) << "resztka";
    REQUIRE_OK(c.installer.update("gog:7"));
    CHECK(read_file(exe) == kBig + "nowy koniec");
    CHECK_FALSE(fs::exists(left));
}

TEST_CASE("Aktualizacja: recover() konczy pozostale pakiety mimo zajetego pliku", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v1(), "1", 60'000, "gog:8", "Druga");
    REQUIRE_OK(c.installer.install("gog:8", "games/Druga", {}));
    publish(f, v2(), "2");
    publish(f, v2(), "2", 60'000, "gog:8", "Druga");
    const fs::path first = c.game() / "bin" / "game.exe";
    const fs::path second = c.game().parent_path() / "Druga" / "bin" / "game.exe";
    const auto lock = [](const fs::path& p) {
        return CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    };
    HANDLE a = lock(first);
    HANDLE b = lock(second);
    CHECK_FALSE(c.installer.update("gog:7").has_value());
    CHECK_FALSE(c.installer.update("gog:8").has_value());
    CloseHandle(b);
    CHECK(c.installer.recover().error().code == app::ClientErrc::disk);  // pierwszy nadal zajęty
    CHECK(read_file(second) == kBig + "nowy koniec");
    CloseHandle(a);
    REQUIRE_OK(c.installer.recover());
    CHECK(read_file(first) == kBig + "nowy koniec");
}

TEST_CASE("Aktualizacja: wersja wycofana w trakcie (410) - nowy indeks i plan", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    publish(f, v2(), "2");

    // Przed pierwszym chunkiem serwer publikuje v3 bez okresu łaski: chunki v2 dają 410.
    bool published = false;
    app::InstallOptions o;
    o.pause = [&] {
        if (!published) {
            published = true;
            auto v3 = v2();
            v3[0].pieces.back() = "trzeci koniec";
            publish(f, v3, "3", 0);
        }
        return false;
    };
    REQUIRE_OK(c.installer.update("gog:7", o));
    CHECK(published);
    CHECK(read_file(c.game() / "bin" / "game.exe") == kBig + "trzeci koniec");
    CHECK(c.installer.check().value().changed.empty());
}

TEST_CASE("Instalacja 8-24: wersja wycofana w trakcie (410) - nowy indeks i plan", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    publish(f, v2(), "2");
    bool published = false;
    app::InstallOptions o;
    o.pause = [&] {
        if (!published) {
            published = true;
            auto v3 = v2();
            v3[0].pieces.back() = "trzeci koniec";
            publish(f, v3, "3", 0);
        }
        return false;
    };
    REQUIRE_OK(c.installer.install("gog:7", "games/Gra", {}, o));
    CHECK(published);
    CHECK(read_file(c.game() / "bin" / "game.exe") == kBig + "trzeci koniec");
}

TEST_CASE("Harmonogram: termin z rozrzutem, ask zostawia, auto naklada", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    infra::UpdateStore store(c.db);
    double r = 0.0;
    app::UpdateScheduler sched(c.installer, store, [&] { return r; });
    constexpr std::int64_t kDay = 24LL * 60 * 60 * 1000;

    CHECK(sched.next_after(1000).value() == 1000 + kDay * 9 / 10);
    r = 1.0;
    CHECK(sched.next_after(1000).value() == 1000 + kDay * 11 / 10);
    REQUIRE(store.set_setting("updates.check_interval", "weekly").has_value());
    r = 0.5;
    CHECK(sched.next_after(0).value() == 7 * kDay);

    publish(f, v2(), "2");
    const std::int64_t t0 = now_ms();
    const auto asked = sched.run_if_due(t0).value();  // brak terminu = zaległe
    REQUIRE(asked.has_value());
    CHECK(asked->pending == std::vector<std::string>{"gog:7"});
    CHECK(asked->applied.empty());
    CHECK(store.next_check_at().value() == t0 + 7 * kDay);
    CHECK_FALSE(sched.run_if_due(t0 + 1000).value().has_value());  // jeszcze nie pora

    REQUIRE(store.set_setting("updates.apply_policy", "auto").has_value());
    const auto applied = sched.run_if_due(t0 + 1000, true).value();
    REQUIRE(applied.has_value());
    CHECK(applied->applied == std::vector<std::string>{"gog:7"});
    CHECK(read_file(c.game() / "bin" / "game.exe") == kBig + "nowy koniec");
    CHECK(store.last_result().value().value().find("gog:7") != std::string::npos);
}

TEST_CASE("Przeglad #2 UPDATE-001/002: nieudana aktualizacja - przyczyna zapisana, ponowienie za godzine",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    infra::UpdateStore store(c.db);
    REQUIRE(store.set_setting("updates.apply_policy", "auto").has_value());
    REQUIRE(store.set_setting("updates.check_interval", "weekly").has_value());
    app::UpdateScheduler sched(c.installer, store, [] { return 0.5; });
    publish(f, v2(), "2");

    const fs::path exe = c.game() / "bin" / "game.exe";
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);  // NOLINT(performance-no-int-to-ptr)
    const std::int64_t t0 = now_ms();
    const auto run = sched.run_if_due(t0, true).value();
    CloseHandle(h);
    REQUIRE(run.has_value());
    CHECK(run->failed == std::vector<std::string>{"gog:7"});
    REQUIRE(run->errors.size() == 1);
    CHECK_FALSE(run->errors[0].empty());
    CHECK(run->errors[0].size() <= 200 + std::string("…").size());
    CHECK(store.next_check_at().value() == t0 + 60LL * 60 * 1000);  // nie za tydzień
    CHECK(store.last_result().value().value().find(run->errors[0]) != std::string::npos);
}

TEST_CASE("8-107: aktualizacja w tle ustepuje, a potem sie konczy", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    Client c(f);
    install_v1(f, c);
    infra::UpdateStore store(c.db);
    REQUIRE(store.set_setting("updates.apply_policy", "auto").has_value());
    app::UpdateScheduler sched(c.installer, store, [] { return 0.5; });
    publish(f, v2(), "2");
    CHECK(c.installer.check("gog:7").value().changed.size() == 1);
    CHECK(c.installer.check("gog:8").value().changed.empty());

    int asked = 0;
    app::InstallOptions busy;
    busy.workers = 1;
    busy.pause = [&] { return ++asked > 1; };  // gracz nacisnął GRAJ w trakcie pobierania
    const std::int64_t t0 = now_ms();
    const auto run = sched.run_if_due(t0, false, busy).value();
    REQUIRE(run.has_value());
    CHECK(run->interrupted);
    CHECK(run->failed.empty());
    CHECK(store.next_check_at().value() == t0);
    REQUIRE(sched.run_if_due(t0).value().value().applied.size() == 1);
    CHECK(read_file(c.game() / "bin" / "game.exe") == kBig + "nowy koniec");
    CHECK(c.installer.check("gog:7").value().changed.empty());
}
