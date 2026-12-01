// PackageInstaller przeciw prawdziwemu es-server w procesie testu (ARCHITECTURE §6.1). Pakiet `gog:7`
// publikuje drugie połączenie SQLite przez `ContentStore` (jak ingest na serwerze).
#include "server_fixture.hpp"

#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/crypto/hash.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/infra/content_store.hpp"

#include <zlib.h>

#include <chrono>
#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es_cli_test;
namespace mf = es::manifest;
namespace fs = std::filesystem;

namespace {

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::vector<std::uint8_t> bytes_of(const std::string& s) {
    return {s.begin(), s.end()};
}

std::vector<std::uint8_t> deflate(const std::string& s) {
    uLongf len = compressBound(static_cast<uLong>(s.size()));
    std::vector<std::uint8_t> out(len);
    REQUIRE(compress2(out.data(), &len, reinterpret_cast<const Bytef*>(s.data()),  // NOLINT: bajty
                      static_cast<uLong>(s.size()), 6) == Z_OK);
    out.resize(len);
    return out;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

const std::string kPart1(100'000, 'A');
const std::string kPart2 = std::string(5000, 'B') + "koniec";
const std::string kReadme = "Czytaj mnie";
const std::string kConfig = "[ustawienia]";

// Pakiet `gog:7`: `bin/game.exe` (chunk bez kompresji + chunk zlib), `docs/readme.txt`, `empty.dat` (pusty),
// `config.ini` (`keep`).
void publish(Fixture& f) {
    // Baza zmigrowana przez serwer; samo połączenie (busy_timeout), bez kontroli tożsamości na połączeniu
    // tylko do odczytu, która przy działającym serwerze potrafi dostać SQLITE_BUSY bez czekania.
    auto opened = es::db::Database::open(f.dir.path / "server" / "server.sqlite");
    INFO("baza serwera: " << (opened ? std::string("ok") : opened.error().message));
    REQUIRE(opened.has_value());
    auto db = std::move(*opened);
    es::srv::infra::ContentStore store(f.dir.path / "server" / "store", db);
    const auto put = [&](const std::string& data, std::uint64_t offset, bool zlib) {
        const auto stored = zlib ? deflate(data) : bytes_of(data);
        const mf::Chunk c{es::crypto::sha256(data), offset, data.size(), stored.size(),
                          zlib ? es::api::ChunkCompression::zlib : es::api::ChunkCompression::none};
        REQUIRE(store.put_chunk(c, stored).has_value());
        return c;
    };
    const auto file = [](std::string path, const std::string& content, std::vector<mf::Chunk> chunks) {
        mf::File fl;
        fl.path = std::move(path);
        fl.size = content.size();
        fl.sha256 = es::crypto::sha256(content);
        fl.chunks = std::move(chunks);
        return fl;
    };
    std::vector<mf::File> files{
        file("bin/game.exe", kPart1 + kPart2, {put(kPart1, 0, false), put(kPart2, kPart1.size(), true)}),
        file("docs/readme.txt", kReadme, {put(kReadme, 0, false)}),
        file("empty.dat", "", {}),
        file("config.ini", kConfig, {put(kConfig, 0, false)}),
    };
    files.back().flags = {es::api::FileFlag::keep};
    const auto m = mf::make_manifest(mf::Unit{es::api::UnitKind::depot, "u"}, files);
    REQUIRE(m.has_value());
    const std::string mbytes = mf::serialize(*m);
    REQUIRE(store.put_manifest(mbytes).has_value());
    mf::EsIndex x;
    x.package_kind = es::api::PackageKind::gog_game;
    x.package_id = "gog:7";
    x.release_label = "1";
    x.source_type = es::api::ReleaseSourceType::gog_build;
    x.source_fields["build_id"] = "1";
    x.install_dir = "Gra";
    x.units = {mf::describe_unit(*m, mbytes)};
    const auto staged = store.stage_version(mf::serialize(x), "gog:7", "Gra", now_ms());
    INFO("stage_version: " << (staged ? std::string("ok") : staged.error().message));
    REQUIRE(staged.has_value());
    const auto id = *staged;
    REQUIRE(store.commit_version(id, now_ms(), 60'000).has_value());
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
    CHECK(read(c.game() / "bin" / "game.exe") == kPart1 + kPart2);
    CHECK(read(c.game() / "docs" / "readme.txt") == kReadme);
    CHECK(fs::file_size(c.game() / "empty.dat") == 0);
    CHECK(c.store.find("gog:7").value()->state == "installed");
    CHECK(c.installer.verify("gog:7").value().empty());

    // Zmieniony plik wykrywa weryfikacja; zmieniony `keep` nie.
    std::ofstream(c.game() / "docs" / "readme.txt", std::ios::trunc) << "zmienione";
    std::ofstream(c.game() / "config.ini", std::ios::trunc) << "moje";
    CHECK(c.installer.verify("gog:7").value() == std::vector<std::string>{"docs/readme.txt"});

    REQUIRE(c.installer.uninstall("gog:7").has_value());
    CHECK_FALSE(fs::exists(c.game() / "bin"));
    CHECK(read(c.game() / "config.ini") == "moje");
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
    CHECK(read(c.game() / "bin" / "game.exe") == kPart1 + kPart2);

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
