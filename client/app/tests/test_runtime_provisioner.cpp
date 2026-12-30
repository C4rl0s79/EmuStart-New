// Emulatory i gry z ROM-ów na kliencie (6b-11b) przeciw prawdziwemu es-server: pakiety środowisk w kolejności
// serwera, ROM przygotowany przez serwer dopiero na żądanie, zapis zestawu, usunięcie.
#include "gog_fakes.hpp"
#include "package_fixture.hpp"

#include "es/cli/app/game_actions.hpp"
#include "es/cli/app/save_owner.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/runtime_service.hpp"

#include <windows.h>
#include <winioctl.h>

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
    FakeRegistry registry;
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
              db, root, registry, [](const fs::path&, const std::wstring&) { return app::ElevatedRun{}; },
              [](const fs::path&) { return app::ScriptFolders{}; }),
          provisioner(session, installer, db),
          actions(session, installer, launcher, finalizer, provisioner) {}
};

void scan(es::db::Database& db, const fs::path& roms) {
    const auto systems =
        es::srv::emu::load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    REQUIRE(
        es::srv::emu::scan_rom_root(db, 1, roms, systems, now_ms(), {}, [](const std::function<void()>& fn) {
            fn();
        }).has_value());
}

// Korzeń z jedną grą SNES; zwraca jej klucz.
std::string scan_game(Fixture& f) {
    const fs::path roms = f.dir.path / "romy";
    fs::create_directories(roms / "snes");
    std::ofstream(roms / "snes" / "Gra (Europe).sfc", std::ios::binary) << "tresc gry";
    auto db = open_server_db(f);
    auto root = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
    REQUIRE(root->bind_text(1, es::common::utf8_of(roms)).has_value());
    REQUIRE(root->step().has_value());
    scan(db, roms);
    REQUIRE(db.execute("DELETE FROM system_defaults WHERE system_id = 'snes'").has_value());
    REQUIRE(
        db.execute(
              "INSERT INTO system_defaults(system_id, choice_key, priority) VALUES('snes', 'core:snes9x', 1)")
            .has_value());
    return "emu:" + db.query_text(
                          "SELECT e.ext_id FROM games g JOIN game_ext_ids e ON e.game_id = g.id "
                          "WHERE g.source = 'emu'")
                        .value()
                        .value();
}

}  // namespace

TEST_CASE("Direct ROM: resume ranges without server package", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    (void)scan_game(f);
    const auto source = f.dir.path / "romy" / "snes" / "Gra (Europe).sfc";
    const std::string bytes((4U << 20U) + 71, 'x');
    std::ofstream(source, std::ios::binary) << bytes;
    auto db = open_server_db(f);
    scan(db, f.dir.path / "romy");
    const auto package = "rom:" + db.query_text("SELECT id FROM rom_variants").value().value();
    Client c(f);
    std::uint64_t received = 0;
    app::InstallOptions options;
    options.fetched = [&](std::uint64_t n) { received += n; };
    options.pause = [&] { return received != 0; };
    const auto first = c.installer.install(package, "roms/resume", {}, options);
    REQUIRE_FALSE(first);
    REQUIRE(first.error().code == app::ClientErrc::paused);
    REQUIRE(received == (4U << 20U));
    options.pause = {};
    REQUIRE_OK(c.installer.install(package, "roms/resume", {}, options));
    CHECK(received == bytes.size());
    CHECK(read_file(f.dir.path / "klient/roms/resume/Gra (Europe).sfc") == bytes);
    CHECK(db.query_text("SELECT count(*) FROM packages WHERE kind='rom'").value().value() == "0");
    const auto bad = c.installer.verify(package, {});
    REQUIRE_OK(bad);
    CHECK(bad->empty());

    // 8-63: program zniknął między zapisem fragmentu a potwierdzeniem; dłuższy plik nie kasuje postępu.
    REQUIRE_OK(c.installer.uninstall(package));
    received = 0;
    options.pause = [&] { return received != 0; };
    REQUIRE_FALSE(c.installer.install(package, "roms/resume", {}, options));
    int parts = 0;
    for (const auto& e : fs::recursive_directory_iterator(f.dir.path / "klient")) {
        if (e.path().extension() == ".es-part") {
            std::ofstream(e.path(), std::ios::binary | std::ios::app) << "smieci";
            ++parts;
        }
    }
    REQUIRE(parts == 1);
    options.pause = {};
    REQUIRE_OK(c.installer.install(package, "roms/resume", {}, options));
    CHECK(received == bytes.size());
    CHECK(read_file(f.dir.path / "klient/roms/resume/Gra (Europe).sfc") == bytes);

    // 8-63: plik podmieniony po skanie pobiera się w nowej wersji, bez czekania na skan.
    REQUIRE_OK(c.installer.uninstall(package));
    fs::remove(source);
    std::ofstream(source, std::ios::binary) << bytes << "nowe";
    REQUIRE_OK(c.installer.install(package, "roms/resume", {}, {}));
    CHECK(read_file(f.dir.path / "klient/roms/resume/Gra (Europe).sfc") == bytes + "nowe");
}

TEST_CASE("8-73: z calej plyty Xboxa klient dostaje sama gre", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    (void)scan_game(f);
    fs::remove_all(f.dir.path / "romy" / "snes");
    fs::create_directories(f.dir.path / "romy" / "xbox");
    const fs::path image = f.dir.path / "romy/xbox/Gra (USA).iso";
    constexpr std::uint64_t kGameAt = 0x18300000;
    std::string game(0x10000, 'g');
    game += "MICROSOFT*XBOX*MEDIA" + std::string((4U << 20U) + 5, 'k');
    {
        std::ofstream(image, std::ios::binary) << "wideo";
        HANDLE h = CreateFileW(image.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(h != INVALID_HANDLE_VALUE);
        DWORD n = 0;
        DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr);  // bez setek MB na dysku
        CloseHandle(h);
        std::fstream out(image, std::ios::binary | std::ios::in | std::ios::out);
        out.seekp(static_cast<std::streamoff>(kGameAt));
        out << game;
    }
    auto db = open_server_db(f);
    scan(db, f.dir.path / "romy");
    const auto package =
        "rom:" + db.query_text("SELECT id FROM rom_variants WHERE system_id = 'xbox'").value().value();
    Client c(f);
    std::uint64_t received = 0;
    app::InstallOptions options;
    options.fetched = [&](std::uint64_t n) { received += n; };
    REQUIRE_OK(c.installer.install(package, "roms/plyta", {}, options));
    CHECK(received == game.size());
    CHECK(read_file(f.dir.path / "klient/roms/plyta/Gra (USA).iso") == game);
    CHECK(fs::file_size(image) == kGameAt + game.size());  // plik serwera zostaje cały
    const auto bad = c.installer.verify(package, {});
    REQUIRE_OK(bad);
    CHECK(bad->empty());
}

TEST_CASE("Direct ROM: finished files of a multi-file game are not downloaded twice", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    (void)scan_game(f);
    fs::remove_all(f.dir.path / "romy" / "snes");
    fs::create_directories(f.dir.path / "romy" / "psx");
    const std::string bin(3000, 'b');
    const std::string cue = "FILE \"Gra.bin\" BINARY";
    std::ofstream(f.dir.path / "romy/psx/Gra.bin", std::ios::binary) << bin;
    std::ofstream(f.dir.path / "romy/psx/Gra.cue", std::ios::binary) << cue;
    auto db = open_server_db(f);
    scan(db, f.dir.path / "romy");
    const auto package =
        "rom:" + db.query_text("SELECT variant_id FROM rom_files WHERE pkg_path = 'Gra.cue'").value().value();
    Client c(f);
    std::uint64_t received = 0;
    app::InstallOptions options;
    options.fetched = [&](std::uint64_t n) { received += n; };
    options.pause = [&] { return received != 0; };  // po pierwszym z dwóch plików
    CHECK(c.installer.install(package, "roms/dwa", {}, options).error().code == app::ClientErrc::paused);
    // 8-106: przerwany ROM da się usunąć, a pobieranie zaczyna się potem od nowa.
    const fs::path started = f.dir.path / "klient/roms/dwa";
    REQUIRE_FALSE(fs::is_empty(started));
    REQUIRE_OK(c.provisioner.uninstall_game("emu:psx:0000000000000000", package));
    CHECK_FALSE(fs::exists(started));
    CHECK_FALSE(c.installer.started_dir(package).value().has_value());
    received = 0;
    CHECK(c.installer.install(package, "roms/dwa", {}, options).error().code == app::ClientErrc::paused);
    CHECK(c.installer.started_dir(package).value() == "roms/dwa");
    options.pause = {};
    REQUIRE_OK(c.installer.install(package, "roms/dwa", {}, options));
    CHECK(received == bin.size() + cue.size());
    const auto bad = c.installer.verify(package, {});
    REQUIRE_OK(bad);
    CHECK(bad->empty());
    CHECK_FALSE(c.installer.update(package).has_value());
}

TEST_CASE("8-43: brak pliku i gra z innego serwera nie zaslaniaja ekranu gry", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string key = scan_game(f);
    publish(f, {{"system.rom", {"bios"}}}, "b1", 60'000, "bios:all", "bios");
    publish(f, {{"retroarch.exe", {"emulator"}}}, "r1", 60'000, "emu:retroarch:nightly", "RetroArch");
    publish(f, {{"snes9x_libretro.dll", {"rdzen"}}}, "c1", 60'000, "core:snes9x:nightly", "snes9x");
    Client c(f);
    auto v = c.actions.view(key);
    REQUIRE_OK(v);
    REQUIRE(v->runtime.has_value());
    REQUIRE_OK(c.actions.install(*v));
    const fs::path rom = f.dir.path / "klient" / app::rom_dir("roms", *v->runtime) / "Gra (Europe).sfc";
    REQUIRE(fs::exists(rom));

    // Zgubione powiązanie: z kompletem plików wraca, bez pliku tylko się nie zapisuje.
    REQUIRE(c.db.execute("DELETE FROM runtime_bindings").has_value());
    fs::rename(rom, f.dir.path / "obok");
    v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK(v->runtime.has_value());
    CHECK_FALSE(c.provisioner.binding(key).value().has_value());
    fs::rename(f.dir.path / "obok", rom);
    REQUIRE_OK(c.actions.view(key));
    CHECK(c.provisioner.binding(key).value().has_value());

    // Ten sam numer zajęty przez grę z innego serwera: instalacja odmawia, odinstalowanie zwalnia miejsce.
    REQUIRE(c.db.execute("UPDATE rom_origins SET server_id = 'inny'").has_value());
    const auto runtime = *v->runtime;
    v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK_FALSE(v->runtime.has_value());
    CHECK(v->state == app::PackageState::installed);
    CHECK_FALSE(c.provisioner.install_game(runtime, {}).has_value());
    REQUIRE_OK(c.actions.uninstall(*v, false));
    CHECK_FALSE(fs::exists(rom));
    CHECK(c.db.query_text("SELECT count(*) FROM runtime_bindings").value() == "0");
    v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK(v->state == app::PackageState::none);
    REQUIRE_OK(c.actions.install(*v));
    CHECK(read_file(rom) == "tresc gry");
}

TEST_CASE("8-62: jeden plik systemowy to jedna kopia dla wszystkich emulatorow", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    publish(f,
            {{"coleco.rom", {"rom"}},
             {"fbneo/a.zip", {"rom"}},
             {"inny.rom", {"cos"}},
             {"pcsx2/bios/a.nvm", {"pamiec"}},
             {"pcsx2/bios/b.nvm", {"pamiec"}},
             {"firmware.bin", {"rom"}},
             {"nvram/gra.bin", {"rom"}}},
            "b1", 60'000, "bios:all", "bios");
    publish(f, {{"mcpx.bin", {"rom"}}}, "x1", 60'000, "bios:xemu", "bios xemu");
    Client c(f);
    REQUIRE_OK(c.provisioner.install("bios:all", {}));
    REQUIRE_OK(c.provisioner.install("bios:xemu", {}));
    const fs::path bios = f.dir.path / "klient" / "bios";
    CHECK(fs::equivalent(bios / "all/coleco.rom", bios / "all/fbneo/a.zip"));
    CHECK(fs::equivalent(bios / "all/coleco.rom", bios / "xemu/mcpx.bin"));
    CHECK(fs::hard_link_count(bios / "all/inny.rom") == 1);
    CHECK(fs::hard_link_count(bios / "all/firmware.bin") == 1);
    CHECK(fs::hard_link_count(bios / "all/nvram/gra.bin") == 1);
    CHECK_FALSE(fs::equivalent(bios / "all/pcsx2/bios/a.nvm", bios / "all/pcsx2/bios/b.nvm"));

    // Nowa wersja jednej nazwy nie zmienia pozostałych.
    publish(f, {{"coleco.rom", {"nowy"}}, {"fbneo/a.zip", {"rom"}}}, "b2", 60'000, "bios:all", "bios");
    REQUIRE_OK(c.installer.update("bios:all"));
    CHECK(read_file(bios / "all/coleco.rom") == "nowy");
    CHECK(read_file(bios / "all/fbneo/a.zip") == "rom");
    CHECK(read_file(bios / "xemu/mcpx.bin") == "rom");
    REQUIRE_OK(c.installer.uninstall("bios:xemu"));
    CHECK(read_file(bios / "all/fbneo/a.zip") == "rom");
}

TEST_CASE("8-72: sam emulator otwiera sie bez gry i nie liczy czasu gry", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string probe = read_file(fs::path(ES_LAUNCH_PROBE));  // program testowy udaje emulator
    publish(f, {{"retroarch.exe", {probe}}, {"retroarch.cfg", {"domyslne"}, false, true}}, "r1", 60'000,
            "emu:retroarch:nightly", "RetroArch");
    Client c(f);
    CHECK_FALSE(c.launcher.open_emulator("emu:retroarch:nightly").has_value());  // jeszcze niepobrany
    REQUIRE_OK(c.provisioner.install("emu:retroarch:nightly", {}));
    std::vector<std::string> stages;
    REQUIRE_OK(c.launcher.open_emulator("emu:retroarch:nightly",
                                        [&](const std::string& s) { stages.push_back(s); }));
    CHECK(stages.back() == "Emulator otwarty");
    // Program testowy zapisuje swoje argumenty do pliku o nazwie pierwszego z nich.
    const std::string args = read_file(f.dir.path / "klient/emulators/retroarch/nightly/-f");
    CHECK(args.contains("--appendconfig"));
    CHECK(args.ends_with("--menu|"));
    CHECK(c.db.query_text("SELECT count(*) FROM play_sessions").value() == "0");
    CHECK_FALSE(fs::exists(f.dir.path / "klient/data/tmp/gra/retroarch_session.cfg"));
}

TEST_CASE("6b-11b: katalogi pakietow emulatorow i gier", "[fast][client]") {
    CHECK(app::runtime_dir("emu:retroarch:nightly") == "emulators/retroarch/nightly");
    CHECK(app::runtime_dir("core:snes9x:nightly") == "cores/nightly");
    CHECK(app::runtime_dir("core:capsimg:nightly") == "bios/all");
    CHECK(app::runtime_dir("bios:all") == "bios/all");
    CHECK(app::runtime_dir("rom:7").empty());
    CHECK(app::runtime_dir("gog:7").empty());
}

TEST_CASE("A1-5: poza Windows klient nie bierze programow dla Windows", "[fast][client]") {
    for (const char* program : {"emu:retroarch:nightly", "core:snes9x:nightly", "core:capsimg:nightly"}) {
        CHECK(app::runs_here(program, true));
        CHECK_FALSE(app::runs_here(program, false));
    }
    for (const char* data : {"bios:all", "rom:7"}) {
        CHECK(app::runs_here(data, false));
    }
}

TEST_CASE("6b-11b: emulatory z serwera, gra z ROM-u z przygotowaniem na serwerze, usuniecie",
          "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string key = scan_game(f);
    Client c(f);
    const fs::path root = f.dir.path / "klient";

    // Serwer nie ma emulatora: powód zamiast pakietu.
    auto v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK_FALSE(v->package.has_value());
    CHECK_FALSE(v->problem.empty());

    publish(f, {{"system.rom", {"bios"}}}, "b1", 60'000, "bios:all", "bios");
    const std::string probe = read_file(fs::path(ES_LAUNCH_PROBE));  // program testowy udaje emulator
    publish(f, {{"retroarch.exe", {probe}}, {"retroarch.cfg", {"domyslne"}, false, true}}, "r1", 60'000,
            "emu:retroarch:nightly", "RetroArch");
    publish(f, {{"snes9x_libretro.dll", {"rdzen"}}}, "c1", 60'000, "core:snes9x:nightly", "snes9x");
    publish(f, {{"mgba_libretro.dll", {"drugi"}}}, "c2", 60'000, "core:mgba:nightly", "mgba");

    auto missing = c.provisioner.missing();
    REQUIRE_OK(missing);
    REQUIRE(missing->size() == 4);
    CHECK(missing->front().package == "bios:all");

    // Wstrzymanie (polecenie gracza) zostawia pakiet do dokończenia.
    app::InstallOptions paused;
    paused.pause = [] { return true; };
    CHECK(c.provisioner.install("core:mgba:nightly", paused).error().code == app::ClientErrc::paused);
    REQUIRE_OK(c.provisioner.install("core:mgba:nightly", {}));
    CHECK(read_file(root / "cores/nightly/mgba_libretro.dll") == "drugi");

    v = c.actions.view(key);
    REQUIRE_OK(v);
    REQUIRE(v->runtime.has_value());
    CHECK(v->state == app::PackageState::none);

    // 6b-21: emulator gry i systemu; wybór gry ma pierwszeństwo, pusty wraca do wyboru serwera.
    {
        auto db = open_server_db(f);
        REQUIRE(db.execute("INSERT INTO system_defaults(system_id, choice_key, priority) VALUES('snes', "
                           "'core:mgba', 2)")
                    .has_value());
    }
    const auto core_now = [&] { return c.actions.view(key)->runtime->core.value_or(""); };
    v = c.actions.view(key);
    REQUIRE(v->runtime->options.size() == 2);
    const std::string mgba = "retroarch|mgba|nightly";
    CHECK(app::GameActions::emulator_key(v->runtime->options.back().choice) == mgba);
    const auto list = c.provisioner.system_emulators();
    REQUIRE_OK(list);
    REQUIRE(list->items.size() == 1);
    CHECK(list->items[0].system_id == "snes");
    CHECK_FALSE(list->items[0].choice.has_value());
    CHECK(list->items[0].options == v->runtime->options);
    REQUIRE_OK(c.provisioner.choose_system_emulator("snes", v->runtime->options.back().choice));
    CHECK(c.provisioner.system_emulators()->items.at(0).choice == v->runtime->options.back().choice);
    CHECK(core_now() == "core:mgba:nightly");
    CHECK(c.actions.view(key)->runtime->choice_source == es::api::RuntimeChoiceSource::system);
    REQUIRE_OK(c.actions.choose_emulator(*v, "retroarch|snes9x|nightly"));
    CHECK(core_now() == "core:snes9x:nightly");
    CHECK(c.actions.view(key)->runtime->choice_source == es::api::RuntimeChoiceSource::game);
    CHECK(c.actions.choose_emulator(*v, "obcy||stable").error().code == app::ClientErrc::protocol);
    REQUIRE_OK(c.actions.choose_emulator(*v, ""));
    REQUIRE_OK(c.provisioner.choose_system_emulator("snes", std::nullopt));
    CHECK(c.actions.view(key)->runtime->choice_source == es::api::RuntimeChoiceSource::default_);

    v = c.actions.view(key);
    REQUIRE_OK(c.actions.install(*v));
    REQUIRE(c.launcher.remembered(key).has_value());
    // Konto jeszcze niepotwierdzone: gra otwiera się z zapamiętanych danych, a nic nie wychodzi na serwer.
    c.session.hold(true);
    CHECK(c.session.offline());
    CHECK(c.session.login().empty());
    CHECK(c.launcher.upload_sessions().error().code == app::ClientErrc::network);
    {
        const auto kept = c.actions.view(key);
        REQUIRE_OK(kept);
        CHECK(kept->runtime.has_value());
        CHECK(kept->state == app::PackageState::installed);
    }
    c.session.hold(false);
    REQUIRE(c.db.execute("UPDATE rom_origins SET server_id='inny'").has_value());
    CHECK_FALSE(c.launcher.remembered(key).has_value());
    // Ekran gry otwiera się z powodem, a gra nie uruchomi się z cudzych plików.
    REQUIRE_OK(c.provisioner.resolve(key));
    {
        const auto other = c.actions.view(key);
        REQUIRE_OK(other);
        CHECK_FALSE(other->runtime.has_value());
        CHECK(other->problem.contains("innego serwera"));
        CHECK(other->state == app::PackageState::installed);
    }
    auto reset_owner = c.db.prepare("UPDATE rom_origins SET server_id=?1");
    REQUIRE(reset_owner->bind_text(1, c.session.identity().server_id).has_value());
    REQUIRE(reset_owner->step().has_value());
    CHECK(read_file(root / "bios/all/system.rom") == "bios");
    CHECK(read_file(root / "emulators/retroarch/nightly/retroarch.exe") == probe);
    CHECK(read_file(root / "cores/nightly/snes9x_libretro.dll") == "rdzen");
    const fs::path rom = root / app::rom_dir("roms", *v->runtime) / "Gra (Europe).sfc";
    CHECK(read_file(rom) == "tresc gry");
    CHECK(c.provisioner.missing()->empty());

    // Awaria po zatwierdzeniu pakietu, przed zapisem zestawu. Obce zamiary zostają poza bieżącym kontem.
    REQUIRE(c.db.execute("INSERT INTO runtime_intent SELECT 'obcy', b.*, p.rel_dir FROM runtime_bindings b "
                         "JOIN packages_installed p ON p.package_id = b.rom_pkg")
                .has_value());
    REQUIRE(c.db.execute("DELETE FROM runtime_bindings").has_value());
    REQUIRE_OK(c.provisioner.recover_bindings());
    CHECK_FALSE(c.provisioner.binding(key).value().has_value());
    auto owner = c.db.prepare("UPDATE runtime_intent SET server_id = ?1");
    REQUIRE(owner->bind_text(1, c.session.identity().server_id).has_value());
    REQUIRE(owner->step().has_value());
    REQUIRE(c.db.execute("UPDATE packages_installed SET state='installing' WHERE package_id LIKE 'rom:%'")
                .has_value());
    REQUIRE_OK(c.provisioner.recover_bindings());
    CHECK_FALSE(c.provisioner.binding(key).value().has_value());
    REQUIRE(c.db.execute("UPDATE packages_installed SET state='installed' WHERE package_id LIKE 'rom:%'")
                .has_value());
    REQUIRE_OK(c.provisioner.recover_bindings());
    CHECK(c.db.query_text("SELECT count(*) FROM runtime_intent").value() == "0");

    auto b = c.provisioner.binding(key);
    REQUIRE_OK(b);
    REQUIRE(b->has_value());
    CHECK((*b)->rom == v->runtime->rom);
    CHECK((*b)->core == std::optional<std::string>("core:snes9x:nightly"));

    // Wycofany pakiet używany przez grę zostaje, nieużywany znika.
    CHECK(c.provisioner.prune({"core:snes9x:nightly", "bios:all", "core:mgba:nightly", "gog:7"}).value() ==
          1);
    CHECK(fs::exists(root / "cores/nightly/snes9x_libretro.dll"));
    CHECK_FALSE(fs::exists(root / "cores/nightly/mgba_libretro.dll"));

    v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK(v->state == app::PackageState::installed);

    // GRAJ: usunięty ręcznie rdzeń wraca, emulator dostaje rdzeń, ustawienia i ROM, sesja jest zapisana.
    REQUIRE_OK(c.installer.uninstall("core:snes9x:nightly"));
    std::vector<std::string> stages;
    app::InstallOptions play;
    play.stage = [&](const std::string& s) { stages.push_back(s); };
    auto played = c.actions.play(*v, play);
    REQUIRE_OK(played);
    CHECK(played->ended_at - played->started_at >= 500);
    CHECK(std::ranges::contains(stages, "Gra uruchomiona"));
    CHECK(stages.back() == "Wysyłanie zapisów gry");  // 6c-2
    CHECK(fs::exists(root / "cores/nightly/snes9x_libretro.dll"));
    // Znacznik programu testowego = pierwszy argument (`-f`) w katalogu emulatora.
    const std::string args = read_file(root / "emulators/retroarch/nightly/-f");
    CHECK(args.find("snes9x_libretro.dll|--appendconfig|") != std::string::npos);
    CHECK(args.find("Gra (Europe).sfc|") != std::string::npos);
    CHECK(args.find("--config|") != std::string::npos);
    CHECK_FALSE(fs::exists(root / "data/tmp/gra"));
    CHECK(read_file(root / "emulators/retroarch/nightly/retroarch.cfg") == "domyslne");
    CHECK(c.db.query_text("SELECT core FROM save_locations").value() ==
          std::optional<std::string>("snes9x_libretro"));
    // Zapisy osobno dla konta i wersji gry, bez id z bazy serwera (ADR 0022).
    const fs::path saves = root / "saves" /
                           app::save_folder({c.session.identity().server_id, c.session.user_id(), "alice"}) /
                           "retroarch/snes9x_libretro" / v->runtime->launch_profile.save_key;
    CHECK(v->runtime->launch_profile.save_key.starts_with("snes_"));
    CHECK(fs::is_directory(saves / "states"));
    CHECK(c.db.query_text("SELECT value FROM settings WHERE key = 'save_account'").value() ==
          std::optional<std::string>("alice"));

    infra::LibraryCache cache(c.db);
    api::LibraryPage page;
    page.upserts = {{.id = key, .source = api::GameSource::emu, .title = "Gra", .sort_title = "Gra"}};
    REQUIRE(cache.apply(page, true).has_value());
    CHECK(cache.all(true)->size() == 1);
    REQUIRE_OK(c.actions.uninstall(*v));
    CHECK(cache.all(true)->empty());
    CHECK_FALSE(fs::exists(rom));
    CHECK(fs::is_directory(saves));
    CHECK_FALSE(c.provisioner.binding(key)->has_value());
    CHECK(fs::exists(root / "emulators/retroarch/nightly/retroarch.exe"));
}

namespace {

// Dwa osobne testy, a nie sekcje: pod ASan razem nie mieszczą się w limicie czasu jednego testu.
void newer_revision(bool server_stops) {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const std::string key = scan_game(f);
    publish(f, {{"system.rom", {"bios"}}}, "b1", 60'000, "bios:all", "bios");
    publish(
        f, {{"retroarch.exe", {read_file(fs::path(ES_LAUNCH_PROBE))}}, {"retroarch.cfg", {"x"}, false, true}},
        "r1", 60'000, "emu:retroarch:nightly", "RetroArch");
    publish(f, {{"snes9x_libretro.dll", {"rdzen"}}}, "c1", 60'000, "core:snes9x:nightly", "snes9x");
    Client c(f);
    auto v = c.actions.view(key);
    REQUIRE_OK(v);
    REQUIRE(v->runtime.has_value());
    REQUIRE_OK(c.actions.install(*v));
    const api::RuntimeResolution first = *v->runtime;
    const fs::path root = f.dir.path / "klient";

    // Nowsza rewizja zmienia wersję domyślną serwera, a zainstalowana gra zostaje przy swojej.
    const fs::path roms = f.dir.path / "romy";
    std::ofstream(roms / "snes" / "Gra (Europe) (Rev 1).sfc", std::ios::binary) << "nowsza tresc gry";
    std::string newer;
    {
        auto db = open_server_db(f);
        scan(db, roms);
        newer = db.query_text("SELECT max(id) FROM rom_variants").value().value();
        REQUIRE(newer != std::to_string(first.variant_id));
        const auto by_default = es::srv::emu::resolve_game_runtime(db, 1, 1, std::nullopt);
        REQUIRE(by_default.has_value());
        REQUIRE(std::to_string(by_default->variant_id) == newer);
    }
    v = c.actions.view(key);
    REQUIRE_OK(v);
    CHECK(v->state == app::PackageState::installed);
    CHECK(v->runtime->rom == first.rom);
    CHECK(v->runtime->launch_profile.save_key == first.launch_profile.save_key);

    if (server_stops) {
        f.admin.reset();
        f.server.reset();
        v = c.actions.view(key);
        REQUIRE_OK(v);
        CHECK(v->details.title == "Gra");
        CHECK(v->state == app::PackageState::installed);
        REQUIRE_OK(c.actions.play(*v));
        CHECK(fs::exists(root / "emulators/retroarch/nightly/-f"));
        CHECK(c.actions.view("gog:99").error().code == app::ClientErrc::network);

        // 8-11: to samo wydanie dołączone do innej gry startuje spod jej klucza i daje się odinstalować.
        const std::string main = "emu:snes:0123456789abcdef";
        auto join = c.db.prepare("INSERT INTO releases(game_id, main_id, title) VALUES(?1, ?2, 'Gra')");
        REQUIRE((join && join->bind_text(1, key) && join->bind_text(2, main) && join->step()));
        v = c.actions.view(main);
        REQUIRE_OK(v);
        CHECK(v->details.id == main);
        CHECK(v->state == app::PackageState::installed);
        REQUIRE(v->runtime.has_value());
        CHECK(v->runtime->game_id == main);
        CHECK(v->runtime->launch_profile.save_key == first.launch_profile.save_key);
        // Główna gra ma też własną wersję w innym folderze: znikają obie.
        auto twin = c.db.prepare(
            "INSERT INTO packages_installed SELECT 'rom:999', kind, game_id, 'roms/snes/inna/999', "
            "index_sha256, "
            "install_manifest_sha256, selection_json, state, auto_installed, installed_at, last_checked_at "
            "FROM "
            "packages_installed WHERE package_id = ?1");
        REQUIRE((twin && twin->bind_text(1, first.rom) && twin->step()));
        const fs::path own = root / "roms" / "snes" / "inna" / "999";
        fs::create_directories(own.parent_path());
        fs::copy(root / app::rom_dir("roms", first), own, fs::copy_options::recursive);
        REQUIRE_OK(c.provisioner.uninstall_game(main, "rom:999"));
        CHECK_FALSE(fs::exists(own));
        CHECK_FALSE(fs::exists(root / app::rom_dir("roms", first)));
        CHECK_FALSE(c.provisioner.binding(main)->has_value());
    } else {
        REQUIRE(v->details.variants.size() == 2);
        CHECK_FALSE(v->details.variant_choice.has_value());
        REQUIRE_OK(c.actions.choose_variant(key, std::stoll(newer)));
        CHECK(c.actions.choose_variant(key, 999).error().code == app::ClientErrc::protocol);
        v = c.actions.view(key);
        REQUIRE_OK(v);
        CHECK(v->details.variant_choice == std::stoll(newer));
        CHECK(v->state == app::PackageState::none);
        REQUIRE_OK(c.actions.install(*v));
        CHECK(fs::exists(root / app::rom_dir("roms", first)));
        CHECK(fs::exists(root / app::rom_dir("roms", *v->runtime)));
        REQUIRE_OK(c.actions.choose_variant(key, std::nullopt));
        CHECK_FALSE(c.actions.view(key)->details.variant_choice.has_value());
        REQUIRE_OK(c.actions.uninstall(*v));
        CHECK_FALSE(fs::exists(root / app::rom_dir("roms", first)));
        CHECK_FALSE(fs::exists(root / app::rom_dir("roms", *v->runtime)));
        CHECK(c.db.query_text("SELECT count(*) FROM packages_installed WHERE package_id LIKE 'rom:%'")
                  .value() == std::optional<std::string>("0"));
    }
}

}  // namespace

TEST_CASE("6b-13, 8-11: gra z ROM-u bez serwera, takze jako wydanie innej gry", "[fast][client]") {
    newer_revision(true);
}

TEST_CASE("6b-13: nowa rewizja w kolekcji - wybor konta, usuniecie obu wersji", "[fast][client]") {
    newer_revision(false);
}
