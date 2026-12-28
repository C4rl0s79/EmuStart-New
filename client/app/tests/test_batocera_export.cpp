// Eksport do Batocery (8-71) przeciw prawdziwemu es-server: pobranie bez instalacji, płyty, archiwa, BIOS.
#include "gog_fakes.hpp"
#include "package_fixture.hpp"

#include "es/cli/app/batocera_export.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"
#include "es/srv/emu/rom_indexer.hpp"

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// ZIP z jednym plikiem `Paczka.smc` o treści "abc".
constexpr std::string_view kZip =
    "504b030414000000000000002100c241243503000000030000000a0000005061637a6b612e736d63616263504b010214"
    "0014000000000000002100c241243503000000030000000a00000000000000000000008001000000005061637a6b612e"
    "736d63504b05060000000001000100380000002b0000000000";

std::string zip_bytes() {
    std::string out;
    for (std::size_t i = 0; i < kZip.size(); i += 2) {
        out += static_cast<char>(std::stoi(std::string(kZip.substr(i, 2)), nullptr, 16));
    }
    return out;
}

std::string real_table() {
    return read_file(fs::path(ES_BATOCERA_JSON));
}

}  // namespace

TEST_CASE("8-71: tabela Batocery ma kazdy system serwera", "[fast][client]") {
    const auto table = app::parse_batocera(real_table());
    REQUIRE(table);
    const auto systems =
        es::srv::emu::load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    for (const auto& s : systems.systems) {
        INFO(s.id);
        CHECK(table->contains(s.id));
    }
    CHECK(table->at("segacd").folder == "megacd");
    CHECK(table->at("psx").m3u);
    CHECK_FALSE(table->at("3do").m3u);
    CHECK_FALSE(app::parse_batocera(R"({"systems":[{"id":"x","folder":"../x"}]})"));
    CHECK_FALSE(app::parse_batocera(R"({"systems":[{"id":"x","folder":"x","bios":[{"file":"../../x"}]}]})"));
    CHECK_FALSE(app::parse_batocera("nie json"));
}

TEST_CASE("8-71: eksport pobiera brakujace gry i uklada je jak Batocera", "[fast][client]") {
    Fixture f;
    fs::create_directories(f.dir.path / "klient" / "data");
    const fs::path roms = f.dir.path / "romy";
    put(roms / "snes/Gra (Europe).sfc", "tresc gry");
    put(roms / "psx/Plyty (Europe) (Disc 1).chd", std::string((4U << 20U) + 9, 'a'));
    put(roms / "psx/Plyty (Europe) (Disc 2).chd", "druga");
    put(roms / "snes/Paczka (Europe).zip", zip_bytes());
    auto server = open_server_db(f);
    auto add = server.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
    REQUIRE(add->bind_text(1, es::common::utf8_of(roms)).has_value());
    REQUIRE(add->step().has_value());
    const auto systems =
        es::srv::emu::load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    REQUIRE(es::srv::emu::scan_rom_root(server, 1, roms, systems, now_ms(), {},
                                        [](const std::function<void()>& fn) { fn(); })
                .has_value());
    std::vector<std::string> ids{"gog:7"};
    auto keys =
        server.prepare("SELECT 'emu:' || ext_id FROM game_ext_ids WHERE source = 'emu' ORDER BY ext_id");
    while (keys->step().value()) {
        ids.push_back(keys->column_text(0));
    }
    REQUIRE(ids.size() == 4);

    app::Session session(enrolled(f), quick());
    auto db = infra::open_client_db(f.dir.path / "klient/data/client.sqlite").value();
    const auto root = infra::ClientRoot::open(f.dir.path / "klient").value();
    app::PackageInstaller installer(session, db, root);
    app::RuntimeProvisioner provisioner(session, installer, db);
    const auto plan = app::plan_export(session, ids, {});
    REQUIRE_OK(plan);
    CHECK(plan->skipped == 1);
    REQUIRE(plan->games.size() == 3);

    const fs::path out = f.dir.path / "klient/Export/Batocera";
    const auto table = app::parse_batocera(real_table()).value();
    std::uint64_t received = 0;
    app::InstallOptions options;
    options.fetched = [&](std::uint64_t n) { received += n; };
    const auto run = [&] {
        return app::run_export(installer, provisioner, db, *plan, table, out, ES_EXTRACT_EXE, options);
    };
    options.pause = [&] { return received >= (4U << 20U); };  // przerwane w trakcie pierwszej płyty
    const auto paused = run();
    REQUIRE_FALSE(paused);
    CHECK(paused.error().code == app::ClientErrc::paused);
    options.pause = {};
    const auto done = run();
    REQUIRE_OK(done);
    CHECK(done->games == 3);
    CHECK(done->failed == 0);
    CHECK(done->unreadable == 0);
    std::uint64_t all = 0;
    for (const auto& g : plan->games) {
        all += g.size;
    }
    CHECK(received == all);  // nic nie pobrane dwa razy
    CHECK(read_file(out / "roms/snes/Gra (Europe).sfc") == "tresc gry");
    CHECK(read_file(out / "roms/psx/Plyty (Europe) (Disc 2).chd") == "druga");
    CHECK(fs::file_size(out / "roms/psx/Plyty (Europe) (Disc 1).chd") == (4U << 20U) + 9);
    CHECK(read_file(out / "roms/psx/Plyty (Europe).m3u") ==
          "Plyty (Europe) (Disc 1).chd\nPlyty (Europe) (Disc 2).chd\n");
    CHECK(read_file(out / "roms/snes/Paczka (Europe).zip") == zip_bytes());  // SNES czyta ZIP
    CHECK_FALSE(fs::exists(out / ".pobieranie"));
    CHECK(infra::PackageStore(db).installed().value().empty());  // nic nie zostało zainstalowane

    CHECK(done->bios == 0);  // żadnego pakietu BIOS na tym komputerze

    // Drugi raz: gotowe gry pominięte. Obcy plik o tej samej nazwie nie jest nadpisany.
    received = 0;
    REQUIRE_OK(run());
    CHECK(received == 0);
    put(out / "roms/snes/Gra (Europe).sfc", "cudzy plik");
    const auto other = run();
    REQUIRE_OK(other);
    CHECK(other->failed == 1);
    CHECK(read_file(out / "roms/snes/Gra (Europe).sfc") == "cudzy plik");

    // Zainstalowana gra idzie do eksportu z dysku.
    fs::remove_all(out);
    for (const auto& g : plan->games) {
        REQUIRE_OK(installer.install(g.package, "roms/" + g.package.substr(4), {}, {}));
    }
    received = 0;
    const auto local = run();
    REQUIRE_OK(local);
    CHECK(local->games == 3);
    CHECK(received == 0);
    CHECK(read_file(out / "roms/snes/Gra (Europe).sfc") == "tresc gry");

    // Archiwum, którego Batocera nie czyta, jest rozpakowane; plik systemowy trafia pod właściwą nazwę.
    app::BatoceraSystems strict;
    strict["snes"] = {"snes", {"smc"}, false, {}};
    strict["psx"] = {
        "psx",
        {"chd"},
        true,
        {{"scph.bin", {"900150983cd24fb0d6963f7d28e17f72"}}, {"brak.bin", {"00"}}, {"dc/system.rom", {}}}};
    publish(f, {{"jp/inna nazwa.bin", {"abc"}}, {"system.rom", {"bios"}}, {"mame/zestaw.zip", {"x"}}}, "b1",
            60'000, "bios:all", "bios");
    REQUIRE_OK(provisioner.install("bios:all", {}));
    fs::remove_all(out);
    const auto bios =
        app::run_export(installer, provisioner, db, *plan, strict, out, ES_EXTRACT_EXE, options);
    REQUIRE_OK(bios);
    CHECK(bios->unreadable == 1);  // .sfc spoza listy formatów, a nie archiwum: idzie bez zmian
    CHECK(bios->bios == 2);
    CHECK(read_file(out / "roms/snes/Paczka (Europe)/Paczka.smc") == "abc");
    CHECK_FALSE(fs::exists(out / "roms/snes/Paczka (Europe).zip"));
    CHECK(read_file(out / "bios/scph.bin") == "abc");
    CHECK(read_file(out / "bios/dc/system.rom") == "bios");
    CHECK_FALSE(fs::exists(out / "bios/mame"));  // bez gier z automatów
}
