#include "zip_fixture.hpp"

#include "es/crypto/hash.hpp"
#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/emu_package.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>

using namespace es::srv::emu;
using es::srv::emu::test::write_zip;
namespace fs = std::filesystem;
namespace mf = es::manifest;

namespace {

struct Fixture {
    fs::path dir = fs::temp_directory_path() / ("es_emu_pkg_" + std::to_string(std::random_device{}()));
    es::db::Database db = es::db::Database::open_memory().value();
    SystemsCatalog systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    EmulatorCatalog catalog = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), systems).value();
    es::srv::infra::ContentStore store{dir / "store", db};
    ArchiveExtractor extractor{fs::path(ES_EXTRACT_EXE)};
    std::string tag = "v1";
    std::string stamp = "Tue, 22 Dec 2026 06:38:04 GMT";
    std::string asset;                      // nazwa paczki w odpowiedzi GitHuba
    std::map<std::string, fs::path> files;  // adres (fragment) → plik do „pobrania”
    int net_status = 200;
    NeededItem duck{"duckstation", {}, {"psx"}};
    EmuNet net;

    Fixture() {
        fs::create_directories(dir);
        REQUIRE(es::db::migrate(db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                    .has_value());
        REQUIRE(seed_catalogs(db, systems, catalog).has_value());
        net.send = [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
            es::net::Response res;
            res.result(200);
            res.set(boost::beast::http::field::last_modified, stamp);
            if (r.method == boost::beast::http::verb::get) {
                res.body() = R"({"tag_name":")" + tag +
                             R"(","draft":false,"prerelease":false,"assets":[{"name":")" + asset +
                             R"(","browser_download_url":"https://github.com/x/)" + asset + R"("}]})";
            }
            return res;
        };
        net.send_to_file = [this](const es::net::PublicRequest& r, const fs::path& file,
                                  std::uint64_t) -> es::net::NetResult<es::net::Response> {
            for (const auto& [part, src] : files) {
                if (r.url.contains(part)) {
                    fs::copy_file(src, file, fs::copy_options::overwrite_existing);
                }
            }
            es::net::Response res;
            res.result(static_cast<unsigned>(net_status));
            return res;
        };
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    std::string check(const NeededItem& item) {
        auto r = check_item(db, catalog, net, dir / "dl", item, 1000);
        return r ? r->outcome : "blad: " + r.error();
    }
    std::string pack(const NeededItem& item) {
        auto r = package_item(db, store, extractor, catalog, dir / "dl", dir / "work", item, 2000);
        return r ? *r : "blad: " + r.error();
    }
    mf::EsIndex index(const std::string& id) {
        const auto sha = store.current_index(id).value();
        REQUIRE(sha.has_value());
        return mf::parse_index(store.read_index(*sha).value()).value();
    }
    std::map<std::string, mf::File> package_files(const std::string& id) {
        std::map<std::string, mf::File> out;
        for (const mf::File& f :
             mf::parse_manifest(store.read_manifest(index(id).units.at(0).manifest).value()).value().files) {
            out[f.path] = f;
        }
        return out;
    }
};

}  // namespace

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

TEST_CASE("6b-8c: rdzen, FBNeo reczny, capsimg, info RetroArcha", "[fast][server][emu]") {
    Fixture f;
    write_zip(f.dir / "core.zip", {{"readme.txt", "r"}, {"snes9x_libretro.dll", "dll"}});
    write_zip(f.dir / "fbneo.zip", {{"fbneo_libretro.dll", "dll"}});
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
    CHECK(f.check(fbneo) == "nowa wersja czeka na zatwierdzenie");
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
