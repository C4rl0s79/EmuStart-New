#include "emu_fixture.hpp"

#include "es/crypto/hash.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/emu_package.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>

using namespace es::srv::emu;
using es::srv::emu::test::Fixture;
using es::srv::emu::test::write_zip;
namespace fs = std::filesystem;

TEST_CASE("6b-8c: emulator - folder nadrzedny, keep, tryb przenosny, druga wersja czeka",
          "[fast][server][emu]") {
    Fixture f;
    f.asset = "duckstation-windows-x64-release.zip";
    const std::string big(std::size_t{5} << 20U, 'x');  // dwa chunki
    write_zip(f.dir / "a.zip",
              {{"duck/duck.exe", big}, {"duck/settings.ini", "[Main]"}, {"duck/saves/a/b.sav", "s"}});
    f.files["release.zip"] = f.dir / "a.zip";
    REQUIRE(f.check(f.duck) == "nowe wydanie, zatwierdzone");
    CHECK(f.pack(f.duck) == "spakowany v1 (4 plików)");

    const auto idx = f.index("emu:duckstation:stable");
    CHECK(idx.release_label == "v1");
    CHECK(idx.install_dir == "DuckStation");
    const auto files = f.package_files("emu:duckstation:stable");
    REQUIRE(files.contains("duck.exe"));  // bez folderu `duck/`
    CHECK(files.at("duck.exe").chunks.size() == 2);
    CHECK(files.at("duck.exe").sha256 == es::crypto::sha256(big));
    CHECK(files.at("duck.exe").flags.empty());
    CHECK(files.at("settings.ini").has_flag(es::api::FileFlag::keep));
    CHECK(files.at("saves/a/b.sav").has_flag(es::api::FileFlag::keep));
    REQUIRE(files.contains("portable.txt"));
    CHECK(files.at("portable.txt").size == 0);
    CHECK_FALSE(fs::exists(f.dir / "work"));
    CHECK_FALSE(fs::exists(download_dir(f.dir / "dl", "duckstation", "v1")));  // paczka zbędna

    CHECK(f.check(f.duck) == "bez zmian");
    CHECK(f.pack(f.duck) == "bez zmian");
    f.tag = "v2";  // kolejna wersja: reguła `manual` → zgoda administratora
    CHECK(f.check(f.duck) == "nowe wydanie, czeka na zatwierdzenie");
    CHECK(f.pack(f.duck) == "bez zmian");
    CHECK(f.index("emu:duckstation:stable").release_label == "v1");
    f.tag = "v3";  // v2 nie doczekała się zgody: jej paczka znika
    CHECK(f.check(f.duck) == "nowe wydanie, czeka na zatwierdzenie");
    CHECK_FALSE(fs::exists(download_dir(f.dir / "dl", "duckstation", "v2")));

    REQUIRE(f.db.execute("UPDATE emulator_releases SET state = 'approved' WHERE version = 'v3'").has_value());
    CHECK(f.pack(f.duck).starts_with("spakowany v3"));
    CHECK(f.index("emu:duckstation:stable").release_label == "v3");
    auto st = f.db.prepare(
        "SELECT group_concat(version || '=' || state, ',') FROM (SELECT version, state "
        "FROM emulator_releases ORDER BY id)");
    REQUIRE(st->step().value());
    CHECK(st->column_text(0) == "v1=retired,v2=retired,v3=current");
}

TEST_CASE("8-100: czekajace wydanie nie omija zgody na skok wersji", "[fast][server][emu]") {
    Fixture f;
    const NeededItem cemu{"cemu", {}, {"wiiu"}};
    f.asset = "cemu-1.0.0-windows-x64.zip";
    write_zip(f.dir / "a.zip", {{"Cemu.exe", "x"}});
    f.files["windows-x64.zip"] = f.dir / "a.zip";
    f.tag = "1.0.0";
    REQUIRE(f.check(cemu) == "nowe wydanie, zatwierdzone");
    f.tag = "3.0.0";
    CHECK(f.check(cemu) == "nowe wydanie, czeka na zatwierdzenie");
    f.tag = "3.0.1";  // krok od czekającej, ale skok od zatwierdzonej
    CHECK(f.check(cemu) == "nowe wydanie, czeka na zatwierdzenie");
    REQUIRE(
        f.db.execute("UPDATE emulator_releases SET state = 'approved' WHERE version = '3.0.1'").has_value());
    f.tag = "3.0.2";
    CHECK(f.check(cemu) == "nowe wydanie, zatwierdzone");
    // Same odrzucone: następna wersja nie jest „pierwszą”.
    REQUIRE(f.db.execute("UPDATE emulator_releases SET state = 'rejected'").has_value());
    f.tag = "3.0.3";
    CHECK(f.check(cemu) == "nowe wydanie, czeka na zatwierdzenie");
}

TEST_CASE("6b-8c: uszkodzona paczka i przerwane pobranie nie daja pakietu", "[fast][server][emu]") {
    Fixture f;
    f.asset = "duckstation-windows-x64-release.zip";
    write_zip(f.dir / "a.zip", {{"duck.exe", "exe"}});
    f.files["release.zip"] = f.dir / "a.zip";
    f.net_status = 503;
    CHECK(f.check(f.duck).starts_with("blad: pobieranie"));
    CHECK(f.pack(f.duck) == "bez zmian");
    f.net_status = 200;
    REQUIRE(f.check(f.duck) == "nowe wydanie, zatwierdzone");

    const fs::path archive = download_dir(f.dir / "dl", "duckstation", "v1") / f.asset;
    REQUIRE(fs::exists(archive));
    std::ofstream(archive, std::ios::binary | std::ios::app) << "zepsute";
    CHECK(f.pack(f.duck).starts_with("blad: paczka na dysku"));
    CHECK_FALSE(f.store.current_index("emu:duckstation:stable").value().has_value());
    CHECK(f.check(f.duck) != "bez zmian");  // uszkodzona i usunięta: pobrana od nowa
    CHECK(f.pack(f.duck) == "spakowany v1 (2 plików)");
}

TEST_CASE("6b-8c: rdzen, FBNeo, capsimg, info RetroArcha", "[fast][server][emu]") {
    Fixture f;
    write_zip(f.dir / "core.zip", {{"readme.txt", "r"}, {"snes9x_libretro.dll", test::core_dll()}});
    write_zip(f.dir / "fbneo.zip", {{"fbneo_libretro.dll", test::core_dll()}});
    write_zip(f.dir / "caps.zip", {{"x/README", "r"}, {"x/CAPSImg.dll", "caps"}});
    write_zip(f.dir / "ra.zip", {{"RetroArch-Win64/retroarch.exe", "ra"}});
    write_zip(f.dir / "info.zip", {{"snes9x_libretro.info", "i"}});
    f.files = {{"snes9x_libretro", f.dir / "core.zip"},
               {"fbneo_libretro", f.dir / "fbneo.zip"},
               {"Windows_x86-64", f.dir / "caps.zip"},
               {"RetroArch.7z", f.dir / "ra.zip"},
               {"info.zip", f.dir / "info.zip"}};

    const NeededItem core{{}, "snes9x", {"snes"}};
    REQUIRE(f.check(core) == "pobrany");
    CHECK(f.pack(core) == "spakowany nightly-20261222 (1 plików)");
    CHECK(f.package_files("core:snes9x:nightly").contains("snes9x_libretro.dll"));
    CHECK(f.index("core:snes9x:nightly").requires_ == std::vector<std::string>{"emu:retroarch:nightly"});
    CHECK(f.check(core) == "bez zmian");

    const NeededItem fbneo{{}, "fbneo", {"fbneo"}};
    REQUIRE(f.check(fbneo) == "pobrany");  // pierwsza wersja od razu
    CHECK(f.pack(fbneo).starts_with("spakowany"));
    f.stamp = "Wed, 23 Dec 2026 06:38:04 GMT";
    CHECK(f.check(fbneo) == "pobrany");   // rdzenie aktualizują się same (decyzja 2026-12-28)
    REQUIRE(f.check(core) == "pobrany");  // zwykły rdzeń: nowa wersja bez pytania
    CHECK(f.pack(core).starts_with("spakowany nightly-20261223"));

    f.asset = "capsimg_5.1_Windows_x86-64.zip";
    const NeededItem caps{{}, "capsimg", {"amiga"}};
    REQUIRE(f.check(caps) == "pobrany");
    CHECK(f.pack(caps) == "spakowany v1 (1 plików)");
    CHECK(f.package_files("core:capsimg:stable").contains("capsimg.dll"));

    const NeededItem ra{"retroarch", {}, {"snes"}};
    REQUIRE(f.check(ra) == "nowe wydanie, zatwierdzone");
    CHECK(f.pack(ra) == "spakowany nightly-20261223 (2 plików)");
    const auto files = f.package_files("emu:retroarch:nightly");
    CHECK(files.contains("retroarch.exe"));
    CHECK(files.contains("info/snes9x_libretro.info"));
}

TEST_CASE("Libretro: inna architektura DLL nie zastepuje pakietu", "[fast][server][emu][libretro]") {
    Fixture f;
    const NeededItem core{{}, "snes9x", {"snes"}};
    write_zip(f.dir / "core.zip", {{"snes9x_libretro.dll", test::core_dll()}});
    f.files["snes9x_libretro"] = f.dir / "core.zip";
    REQUIRE(f.check(core) == "pobrany");
    REQUIRE(f.pack(core).starts_with("spakowany"));
    f.stamp = "Wed, 23 Dec 2026 06:38:04 GMT";
    write_zip(f.dir / "bad.zip", {{"snes9x_libretro.dll", test::core_dll(IMAGE_FILE_MACHINE_ARM64)}});
    f.files["snes9x_libretro"] = f.dir / "bad.zip";
    REQUIRE(f.check(core) == "pobrany");
    CHECK(f.pack(core).contains("Windows x86_64"));
    CHECK(f.index("core:snes9x:nightly").release_label == "nightly-20261222");
}

// Prawdziwe pobranie (~250 MB) i spakowanie RetroArcha oraz rdzenia; poza CI.
TEST_CASE("6b-15: RetroArch i rdzen z prawdziwej sieci do pakietu", "[.live]") {
    Fixture f;
    es::net::PublicHttpsOptions o;
    for (const std::string_view h : emu_allowed_hosts()) {
        o.allowed_hosts.emplace_back(h);
    }
    es::net::PublicHttpsClient client(std::move(o));
    f.net.send = [&](const es::net::PublicRequest& r) { return client.send(r); };
    f.net.send_to_file = [&](const es::net::PublicRequest& r, const fs::path& file, std::uint64_t max) {
        return client.send_to_file(r, file, max);
    };
    for (const NeededItem& item :
         {NeededItem{"retroarch", {}, {"psx"}}, NeededItem{{}, "swanstation", {"psx"}}}) {
        const std::string got = f.check(item);
        INFO(item.emulator_id << item.core << ": " << got);
        CHECK_FALSE(got.starts_with("blad"));
        CHECK(f.pack(item).starts_with("spakowany"));
    }
    CHECK(f.package_files("emu:retroarch:nightly").contains("retroarch.exe"));
    CHECK(f.package_files("emu:retroarch:nightly").contains("info/swanstation_libretro.info"));
}
