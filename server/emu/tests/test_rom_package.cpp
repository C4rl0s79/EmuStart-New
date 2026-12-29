#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/app/packages.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/rom_package.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

using namespace es::srv::emu;
using namespace std::chrono_literals;
namespace api = es::api;
namespace fs = std::filesystem;

namespace {

struct Rom {
    fs::path dir = fs::temp_directory_path() / ("es_rom_pkg_" + std::to_string(std::random_device{}()));
    fs::path roms = dir / "roms";
    es::db::Database db = es::db::Database::open_memory().value();
    SystemsCatalog systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    es::srv::infra::ContentStore store{dir / "store", db};
    es::srv::app::PackageService packages{store};
    RomPackager packager{db, store};
    std::int64_t clock = 1000;

    Rom() {
        fs::create_directories(roms);
        REQUIRE(es::db::migrate(db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                    .has_value());
        auto ins = db.prepare("INSERT INTO library_roots(id, kind, path) VALUES(1, 'roms', ?1)");
        REQUIRE(ins->bind_text(1, es::common::utf8_of(roms)).has_value());
        REQUIRE(ins->step().has_value());
    }
    ~Rom() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Rom(const Rom&) = delete;
    Rom& operator=(const Rom&) = delete;

    void file(const std::string& rel, const std::string& body) const {
        const fs::path p = roms / es::common::path_of(rel);
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << body;
    }
    ScanStats scan(bool forget_missing = false) {
        const auto s = scan_rom_root(
            db, 1, roms, systems, ++clock, {}, [](const std::function<void()>& fn) { fn(); }, {},
            forget_missing);
        REQUIRE(s.has_value());
        return *s;
    }
    std::int64_t number(es::db::Sql sql) {
        auto st = db.prepare(sql);
        REQUIRE(st.has_value());
        REQUIRE(st->step().value());
        return st->column_int(0);
    }
    RomReadiness ready(std::int64_t variant) { return packager.state(variant, clock)->readiness; }
    // Liczba kroków do końca.
    int prepare(std::int64_t variant, std::chrono::milliseconds budget = 60s) {
        for (int n = 1;; ++n) {
            const auto r = packager.step(variant, ++clock, budget);
            INFO((r ? std::string() : r.error()));
            REQUIRE(r.has_value());
            if (r->finished) {
                return n;
            }
            CHECK(ready(variant) == RomReadiness::preparing);
        }
    }
    std::string index(std::int64_t variant) {
        return packages.current_index("rom:" + std::to_string(variant)).value().value();
    }
    es::manifest::EsManifest files(std::int64_t variant) {
        auto st = db.prepare("SELECT id FROM package_versions WHERE package_id = ?1 AND state = 'current'");
        REQUIRE(st->bind_text(1, "rom:" + std::to_string(variant)).has_value());
        REQUIRE(st->step().value());
        return store.single_manifest(st->column_int(0)).value();
    }
    std::expected<std::string, api::ErrorCode> chunk(std::int64_t variant, const std::string& index_hex,
                                                     const es::crypto::Sha256Digest& sha) {
        auto body =
            packages.chunk("rom:" + std::to_string(variant), index_hex, es::crypto::to_hex(sha), clock);
        if (!body) {
            return std::unexpected(body.error());
        }
        return std::string(std::istreambuf_iterator<char>(*body->file.in), {});
    }
};

}  // namespace

TEST_CASE("Direct ROM: metadata and background checksums without packaging", "[fast][server][emu]") {
    Rom r;
    r.file("psx/Game.cue", "FILE \"Game.bin\" BINARY");
    r.file("psx/Game.bin", std::string(2000000, 'a'));
    r.scan();
    const auto variant = r.number("SELECT id FROM rom_variants");
    const auto before = rom_files(r.db, variant);
    REQUIRE(before);
    REQUIRE(before->size() == 2);
    REQUIRE(before->front().unchanged());
    REQUIRE_FALSE(before->front().sha256);
    RomStep step;
    for (int i = 0; i < 10 && !step.finished; ++i) {
        step = r.packager.checksum_step(++r.clock, 0ms).value();
        CHECK(step.total == before->front().size + before->back().size);
        CHECK(step.done <= step.total);
    }
    CHECK(step.finished);
    CHECK(step.done == step.total);
    const auto after = rom_files(r.db, variant);
    REQUIRE(after);
    REQUIRE(after->size() == 2);
    CHECK(after->front().sha256.has_value());
    CHECK(after->back().sha256.has_value());
    CHECK(after->front().version() == before->front().version());
    CHECK(r.number("SELECT count(*) FROM packages WHERE kind='rom'") == 0);
    r.file("psx/Game.bin", "new");
    CHECK_FALSE(after->front().unchanged());

    // Plik zmieniony w trakcie liczenia: skan zaczyna przegląd od początku.
    r.scan();
    REQUIRE_FALSE(r.packager.checksum_step(++r.clock, 0ms)->finished);
    r.file("psx/Game.bin", "newer one");
    r.scan();
    r.packager.restart_checksums();
    step = {};
    for (int i = 0; i < 10 && !step.finished; ++i) {
        step = r.packager.checksum_step(++r.clock, 0ms).value();
    }
    CHECK(step.finished);
    CHECK(r.number("SELECT count(*) FROM file_objects WHERE state = 'changed' "
                   "AND id IN (SELECT object_id FROM rom_files)") == 0);
}

TEST_CASE("8-63: skan w trakcie liczenia nie gubi sumy duzego pliku", "[fast][server][emu]") {
    Rom r;
    r.file("psx/Game.bin", std::string(5U << 20U, 'a'));
    r.file("psx/Game.cue", "FILE \"Game.bin\" BINARY");
    r.scan();
    // Kroki z zerowym budżetem: skan kończy się po każdym z nich.
    for (int i = 0; i < 12; ++i) {
        REQUIRE(r.packager.checksum_step(++r.clock, 0ms).has_value());
        r.packager.restart_checksums();
    }
    CHECK(r.number("SELECT count(*) FROM file_objects WHERE state = 'changed' "
                   "AND id IN (SELECT object_id FROM rom_files)") == 0);
}

TEST_CASE("8-63: plik podmieniony po skanie to nowa wersja, a dowiazanie folderu nie wchodzi",
          "[fast][server][emu]") {
    Rom r;
    r.file("psx/Gra/Game.chd", "stara wersja");
    r.scan();
    const auto variant = r.number("SELECT id FROM rom_variants");
    auto files = rom_files(r.db, variant).value();
    REQUIRE(files.size() == 1);
    const auto path = files.front().path;
    const auto version = files.front().version();
    refresh_rom_files(r.db, files, ++r.clock);
    CHECK(files.front().version() == version);

    // Ten sam rozmiar i ta sama data, inny plik.
    const auto date = fs::last_write_time(path);
    const auto other = path.parent_path() / "inny";
    std::ofstream(other, std::ios::binary) << "nowa  wersja";
    fs::last_write_time(other, date);
    fs::remove(path);
    fs::rename(other, path);
    CHECK_FALSE(files.front().unchanged());
    refresh_rom_files(r.db, files, ++r.clock);
    CHECK(files.front().unchanged());
    CHECK(files.front().version() != version);
    CHECK(rom_files(r.db, variant).value().front().version() == files.front().version());

    // Folder gry zamieniony na dowiązanie poza bibliotekę: rekord zostaje, plik nie jest wydawany.
    const auto outside = files.front().root.parent_path() / "poza biblioteka";
    fs::rename(path.parent_path(), outside);
    std::ofstream(outside / "Game.chd", std::ios::binary) << "cudzy plik";
    const std::string link =
        "mklink /J \"" + path.parent_path().string() + "\" \"" + outside.string() + "\" >nul";
    REQUIRE(std::system(link.c_str()) == 0);  // NOLINT(cert-env33-c): test tworzy junction narzędziem systemu
    refresh_rom_files(r.db, files, ++r.clock);
    CHECK_FALSE(files.front().unchanged());
    fs::remove(path.parent_path());  // samo dowiązanie
}

TEST_CASE("6b-10b: pakiet rom na zadanie - paczki, chunki z pliku, bez wierszy w chunks",
          "[fast][server][emu]") {
    Rom r;
    const std::string disc = std::string(std::size_t{1} << 20U, 'a') +
                             std::string(std::size_t{1} << 20U, 'a') + std::string(1000, 'b');
    r.file("psx/Gra (Europe).cue", "FILE \"Gra (Europe).bin\" BINARY");
    r.file("psx/Gra (Europe).bin", disc);
    r.scan();
    const std::int64_t v = r.number("SELECT id FROM rom_variants");
    REQUIRE(r.ready(v) == RomReadiness::preparing);
    CHECK(r.packager.state(v, r.clock)->total > disc.size());
    CHECK(r.ready(v + 1) == RomReadiness::missing);

    CHECK(r.prepare(v, 0ms) == 4);  // 3 chunki obrazu i cue
    CHECK(r.ready(v) == RomReadiness::ready);
    CHECK(r.number("SELECT count(*) FROM chunks") == 0);
    const auto m = r.files(v);
    REQUIRE(m.files.size() == 2);
    const auto& bin = m.files[0];
    CHECK(bin.path == "Gra (Europe).bin");
    CHECK(bin.sha256 == es::crypto::sha256(disc));
    REQUIRE(bin.chunks.size() == 3);

    const std::string idx = r.index(v);
    CHECK(r.chunk(v, idx, bin.chunks[0].sha256).value() == disc.substr(0, std::size_t{1} << 20U));
    CHECK(r.chunk(v, idx, bin.chunks[2].sha256).value() == std::string(1000, 'b'));
    CHECK(r.chunk(v, idx, es::crypto::sha256("obce")).error() == api::ErrorCode::chunk_not_in_version);

    // Ponowny skan bez zmian: te same daty plików, pakiet dalej gotowy.
    CHECK(r.scan().objects_changed == 0);
    CHECK(r.ready(v) == RomReadiness::ready);
    CHECK(r.prepare(v) == 1);
    CHECK(r.index(v) == idx);
}

TEST_CASE("6b-10b: zmieniony plik rom - 404, nowa wersja, powrot tresci", "[fast][server][emu]") {
    Rom r;
    r.file("snes/Gra (USA).sfc", "wersja pierwsza");
    r.scan();
    const std::int64_t v = r.number("SELECT id FROM rom_variants");
    r.prepare(v);
    const std::string first = r.index(v);
    const auto sha = r.files(v).files[0].chunks[0].sha256;

    r.file("snes/Gra (USA).sfc", "wersja druga, dluzsza");  // poza serwerem, przed skanem
    CHECK(r.chunk(v, first, sha).error() == api::ErrorCode::not_found);
    CHECK(r.ready(v) == RomReadiness::preparing);
    r.prepare(v);
    const std::string second = r.index(v);
    CHECK(second != first);
    // Klient ze starym indeksem nie psuje nowej wersji.
    CHECK(r.chunk(v, first, sha).error() == api::ErrorCode::not_found);
    CHECK(r.ready(v) == RomReadiness::ready);

    r.file("snes/Gra (USA).sfc", "wersja pierwsza");
    CHECK(r.scan().objects_changed == 1);
    r.prepare(v);
    CHECK(r.index(v) != second);
    CHECK(r.chunk(v, r.index(v), sha).value() == "wersja pierwsza");
}

TEST_CASE("8-112: plik podmieniony w trakcie liczenia - suma starej tresci nie jest zapisana",
          "[fast][server][emu]") {
    Rom r;
    r.file("psx/Gra.cue", "FILE \"Gra.bin\" BINARY");
    r.file("psx/Gra.bin", "stara tresc");
    r.scan();
    const std::int64_t v = r.number("SELECT id FROM rom_variants");
    const auto first = r.packager.step(v, ++r.clock, 0ms);  // policzony pierwszy plik
    REQUIRE(first.has_value());
    REQUIRE_FALSE(first->finished);
    r.file("psx/Gra.bin", "nowa, dluzsza tresc");
    CHECK(r.scan().objects_changed == 1);
    auto last = r.packager.step(v, ++r.clock, 60s);
    CHECK_FALSE(last.has_value());
    CHECK(r.number("SELECT COUNT(*) FROM file_objects WHERE state = 'changed'") >= 1);
    CHECK(r.ready(v) != RomReadiness::ready);
}

TEST_CASE("6b-10b: brak pliku rom - blad z przerwa, znikniecie, numer wersji nie wraca",
          "[fast][server][emu]") {
    Rom r;
    r.file("snes/A (USA).sfc", "a");
    r.scan();
    const std::int64_t v = r.number("SELECT id FROM rom_variants");
    fs::remove(r.roms / "snes" / "A (USA).sfc");
    CHECK_FALSE(r.packager.step(v, r.clock, 60s).has_value());
    CHECK(r.ready(v) == RomReadiness::failed);
    CHECK(r.packager.state(v, r.clock + RomPackager::kRetryAfterMs)->readiness == RomReadiness::preparing);

    r.file("snes/A (USA).sfc", "a");
    r.scan();
    r.prepare(v);
    fs::rename(r.roms / "snes" / "A (USA).sfc", r.dir / "obok.sfc");
    r.scan();
    CHECK(r.ready(v) == RomReadiness::missing);
    CHECK_FALSE(r.packager.step(v, r.clock, 60s).has_value());

    // 8-98: plik wrócił (ten sam numer, rozmiar i data) — wersję znów można pobrać.
    fs::rename(r.dir / "obok.sfc", r.roms / "snes" / "A (USA).sfc");
    r.scan();
    r.prepare(v);
    CHECK(r.ready(v) == RomReadiness::ready);
    fs::remove(r.roms / "snes" / "A (USA).sfc");

    r.file("snes/B (USA).sfc", "b");
    r.scan(true);
    CHECK(r.number("SELECT id FROM rom_variants") > v);
}

TEST_CASE("6b-10b: cel zadania dla wersji gry", "[fast][server][emu]") {
    CHECK(rom_job_variant(rom_job_target(12)) == 12);
    CHECK_FALSE(rom_job_variant("12").has_value());
    CHECK_FALSE(rom_job_variant("variant:12x").has_value());
    CHECK_FALSE(rom_job_variant("").has_value());
}
