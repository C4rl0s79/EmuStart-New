// Magazyn treści pakietów (ADR 0003, ADR 0016): chunki sprawdzane przed zapisem, komplet treści wersji,
// stany wersji i ChunkSet.
#include "temp_dir.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace es::srv::infra;
namespace api = es::api;
namespace crypto = es::crypto;
namespace mf = es::manifest;

namespace {

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

std::vector<std::uint8_t> bytes(const std::string& s) {
    return {s.begin(), s.end()};
}

mf::Chunk raw_chunk(const std::string& s, std::uint64_t offset = 0) {
    return mf::Chunk{crypto::sha256(s), offset, s.size(), s.size(), api::ChunkCompression::none};
}

// Plik z kawałków (każdy kawałek = chunk bez kompresji).
mf::File file_of(std::string path, const std::vector<std::string>& pieces) {
    mf::File f;
    f.path = std::move(path);
    std::string whole;
    for (const std::string& p : pieces) {
        f.chunks.push_back(raw_chunk(p, whole.size()));
        whole += p;
    }
    f.size = whole.size();
    f.sha256 = crypto::sha256(whole);
    return f;
}

std::string manifest_bytes(std::vector<mf::File> files, std::string key = "u") {
    auto m = mf::make_manifest(mf::Unit{api::UnitKind::depot, std::move(key)}, std::move(files));
    REQUIRE(m.has_value());
    return mf::serialize(*m);
}

std::string index_bytes(const std::string& manifest, const std::string& label) {
    const auto m = mf::parse_manifest(manifest);
    REQUIRE(m.has_value());
    mf::EsIndex x;
    x.package_kind = api::PackageKind::gog_game;
    x.package_id = "gog:1207664663";
    x.release_label = label;
    x.source_type = api::ReleaseSourceType::gog_build;
    x.source_fields["build_id"] = "59668003770643715";
    x.install_dir = "Gra";
    x.units = {mf::describe_unit(*m, manifest)};
    REQUIRE(mf::validate(x).has_value());
    return mf::serialize(x);
}

template <class T>
ContentErrc code_of(const ContentResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

void put_raw(ContentStore& store, const std::string& s) {
    REQUIRE(store.put_chunk(raw_chunk(s), bytes(s)).has_value());
}

std::string state_of(Database& db, es::srv::domain::Id id) {
    auto s = db.prepare("SELECT state FROM package_versions WHERE id = ?1");
    REQUIRE(s.has_value());
    REQUIRE(s->bind_int(1, id).has_value());
    REQUIRE(s->step().value());
    return s->column_text(0);
}

}  // namespace

TEST_CASE("Baza 5d-27: wczytywanie do pamieci obejmuje kazdy indeks tabel chunkow", "[fast][infra]") {
    Database db = migrated();
    std::string all;
    for (const auto& q : es::srv::infra::kChunkWarmQueries) {
        INFO(q.view());
        CHECK(db.query_text(q).has_value());
        all += std::string(q.view()) + ' ';
    }
    auto s = db.prepare(
        "SELECT name FROM sqlite_master WHERE type = 'index' AND sql IS NOT NULL "
        "AND tbl_name IN ('chunks', 'chunk_md5c')");
    REQUIRE(s.has_value());
    int n = 0;
    for (auto row = s->step(); row.has_value() && *row; row = s->step()) {
        INFO(s->column_text(0));
        CHECK(all.find("INDEXED BY " + s->column_text(0) + ' ') != std::string::npos);
        ++n;
    }
    CHECK(n == 4);
}

TEST_CASE("ContentStore: chunk sprawdzany przed zapisem, drugi raz bez zmian", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);

    put_raw(store, "alpha");
    put_raw(store, "alpha");
    const auto found = store.find_chunk(crypto::sha256("alpha")).value();
    REQUIRE(found.has_value());
    CHECK(found->size == 5);
    CHECK(found->location == api::ChunkLocation::store);
    CHECK(std::filesystem::exists(found->path));
    CHECK_FALSE(store.find_chunk(crypto::sha256("beta")).value().has_value());

    // Treść niezgodna z SHA-256.
    const auto bad = store.put_chunk(raw_chunk("alpha"), bytes("alphX"));
    REQUIRE_FALSE(bad.has_value());
    CHECK(code_of(bad) == ContentErrc::invalid);
    // csize niezgodny z bajtami.
    CHECK_FALSE(store.put_chunk(raw_chunk("alpha"), bytes("alph")).has_value());
}

TEST_CASE("ContentStore: bomba zlib odrzucona przed zapisem", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);

    const std::string big(1U << 20U, 'x');
    uLongf csize = compressBound(static_cast<uLong>(big.size()));
    std::vector<std::uint8_t> packed(csize);
    REQUIRE(compress(packed.data(), &csize, reinterpret_cast<const Bytef*>(big.data()),  // NOLINT
                     static_cast<uLong>(big.size())) == Z_OK);
    packed.resize(csize);
    // Chunk deklaruje 16 bajtów, a strumień rozpakowuje się do 1 MiB.
    const mf::Chunk lie{crypto::sha256(big.substr(0, 16)), 0, 16, csize, api::ChunkCompression::zlib};
    const auto r = store.put_chunk(lie, packed);
    REQUIRE_FALSE(r.has_value());
    CHECK(code_of(r) == ContentErrc::invalid);
    CHECK_FALSE(store.find_chunk(lie.sha256).value().has_value());
}

TEST_CASE("ContentStore: manifest bez chunka i indeks bez manifestu odrzucone", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const std::string m = manifest_bytes({file_of("a.bin", {"alpha", "beta"})});

    put_raw(store, "alpha");
    const auto no_chunk = store.put_manifest(m);
    REQUIRE_FALSE(no_chunk.has_value());
    CHECK(code_of(no_chunk) == ContentErrc::missing);

    const std::string idx = index_bytes(m, "1.0");
    const auto no_manifest = store.stage_version(idx, "gog:1207664663", "Gra", 10);
    REQUIRE_FALSE(no_manifest.has_value());
    CHECK(code_of(no_manifest) == ContentErrc::missing);

    put_raw(store, "beta");
    REQUIRE(store.put_manifest(m).value() == mf::document_hash(m));
    // Niekanoniczny manifest i indeks obcego pakietu.
    CHECK(code_of(store.put_manifest(m + " ")) == ContentErrc::invalid);
    CHECK(code_of(store.stage_version(idx, "gog:1", "Gra", 10)) == ContentErrc::invalid);
}

TEST_CASE("ContentStore 5c-22: manifest opisuje chunk w postaci zapisanej", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    // Ta sama treść zapisana wcześniej jako `zlib` (np. chunk GOG), a źródło opisuje ją bez kompresji
    // (wycinek SFC).
    const std::string text = "22 bajty tresci pliku.";
    uLongf csize = compressBound(static_cast<uLong>(text.size()));
    std::vector<std::uint8_t> packed(csize);
    REQUIRE(compress(packed.data(), &csize, reinterpret_cast<const Bytef*>(text.data()),  // NOLINT
                     static_cast<uLong>(text.size())) == Z_OK);
    packed.resize(csize);
    REQUIRE(
        store.put_chunk({crypto::sha256(text), 0, text.size(), csize, api::ChunkCompression::zlib}, packed)
            .has_value());

    std::vector<mf::File> files{file_of("DW/SpeechEn.pak", {text})};
    CHECK(code_of(store.put_manifest(manifest_bytes(files))) == ContentErrc::invalid);

    REQUIRE(store.match_stored(files).has_value());
    CHECK(files[0].chunks[0].comp == api::ChunkCompression::zlib);
    CHECK(files[0].chunks[0].csize == csize);
    CHECK(store.put_manifest(manifest_bytes(files)).has_value());

    std::vector<mf::File> missing{file_of("b.bin", {"brak"})};
    CHECK(code_of(store.match_stored(missing)) == ContentErrc::missing);
}

TEST_CASE("ContentStore: staging, commit i poprzednia wersja retiring; ChunkSet wersji", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    for (const char* c : {"alpha", "beta", "gamma"}) {
        put_raw(store, c);
    }
    const std::string m1 = manifest_bytes({file_of("a.bin", {"alpha", "beta"}), file_of("b.bin", {"alpha"})});
    const std::string m2 = manifest_bytes({file_of("a.bin", {"gamma"})});
    REQUIRE(store.put_manifest(m1).has_value());
    REQUIRE(store.put_manifest(m2).has_value());

    const auto v1 = store.stage_version(index_bytes(m1, "1.0"), "gog:1207664663", "Gra", 10).value();
    CHECK(store.stage_version(index_bytes(m1, "1.0"), "gog:1207664663", "Gra", 11).value() == v1);
    CHECK(state_of(db, v1) == "staging");
    REQUIRE(store.commit_version(v1, 20, 1000).has_value());
    CHECK(state_of(db, v1) == "current");
    CHECK(code_of(store.commit_version(v1, 21, 1000)) == ContentErrc::invalid);

    const auto v2 = store.stage_version(index_bytes(m2, "2.0"), "gog:1207664663", "Gra", 30).value();
    REQUIRE(store.commit_version(v2, 40, 1000).has_value());
    CHECK(state_of(db, v1) == "retiring");
    CHECK(state_of(db, v2) == "current");
    {
        auto s = db.prepare(
            "SELECT p.current_version_id, v.retire_after FROM packages p "
            "JOIN package_versions v ON v.id = ?1 WHERE p.id = 'gog:1207664663'");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_int(1, v1).has_value());
        REQUIRE(s->step().value());
        CHECK(s->column_int(0) == v2);
        CHECK(s->column_int(1) == 1040);
    }

    const ChunkSet set1 = store.chunk_set(v1).value();
    CHECK(set1.size() == 2);  // alpha powtórzona w dwóch plikach
    CHECK(set1.contains(crypto::sha256("alpha")));
    CHECK(set1.contains(crypto::sha256("beta")));
    CHECK_FALSE(set1.contains(crypto::sha256("gamma")));
    CHECK(store.chunk_set(v2).value().contains(crypto::sha256("gamma")));
}

TEST_CASE("ChunkSet: duplikaty usuniete, plik zmieniony, nieposortowany i o zlym rozmiarze odrzucony",
          "[fast][content]") {
    const testing::TempDir dir;
    const auto path = dir.file("set.bin");
    const auto a = crypto::sha256("a");
    const auto b = crypto::sha256("b");
    const auto sha = ChunkSet::write(path, {b, a, b}).value();
    const ChunkSet set = ChunkSet::open(path, sha).value();
    CHECK(set.size() == 2);
    CHECK(set.contains(a));
    CHECK_FALSE(set.contains(crypto::sha256("c")));

    const auto rewrite = [&](const std::string& content) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
    };
    const auto as_str = [](const crypto::Sha256Digest& d) { return std::string(d.begin(), d.end()); };

    rewrite(as_str(a) + as_str(b) + "x");
    CHECK(code_of(ChunkSet::open(path, crypto::sha256(as_str(a) + as_str(b) + "x"))) == ContentErrc::invalid);
    CHECK(code_of(ChunkSet::open(path, sha)) == ContentErrc::invalid);  // hash się nie zgadza

    const std::string high = std::max(as_str(a), as_str(b));
    const std::string low = std::min(as_str(a), as_str(b));
    rewrite(high + low);
    CHECK(code_of(ChunkSet::open(path, crypto::sha256(high + low))) == ContentErrc::invalid);
    rewrite(low + low);
    CHECK(code_of(ChunkSet::open(path, crypto::sha256(low + low))) == ContentErrc::invalid);

    CHECK(code_of(ChunkSet::open(dir.file("brak.bin"), sha)) == ContentErrc::io_error);
}

namespace {

struct TwoVersions {
    es::srv::domain::Id v1 = 0;
    es::srv::domain::Id v2 = 0;
    crypto::Sha256Digest i1{};
    crypto::Sha256Digest i2{};
    crypto::Sha256Digest m1{};
    crypto::Sha256Digest m2{};
};

// v1 (alpha, beta) zatwierdzona w t=20, v2 (gamma) w t=40; okres łaski 1000.
TwoVersions two_versions(ContentStore& store) {
    for (const char* c : {"alpha", "beta", "gamma"}) {
        put_raw(store, c);
    }
    const std::string m1 = manifest_bytes({file_of("a.bin", {"alpha", "beta"})});
    const std::string m2 = manifest_bytes({file_of("a.bin", {"gamma"})});
    TwoVersions t;
    t.m1 = store.put_manifest(m1).value();
    t.m2 = store.put_manifest(m2).value();
    const std::string x1 = index_bytes(m1, "1.0");
    const std::string x2 = index_bytes(m2, "2.0");
    t.i1 = mf::document_hash(x1);
    t.i2 = mf::document_hash(x2);
    t.v1 = store.stage_version(x1, "gog:1207664663", "Gra", 10).value();
    REQUIRE(store.commit_version(t.v1, 20, 1000).has_value());
    t.v2 = store.stage_version(x2, "gog:1207664663", "Gra", 30).value();
    REQUIRE(store.commit_version(t.v2, 40, 1000).has_value());
    return t;
}

}  // namespace

TEST_CASE("ContentStore: wersje do serwowania, manifesty i /updates/check", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);

    CHECK(store.current_index("gog:1207664663").value() == t.i2);
    CHECK_FALSE(store.current_index("gog:1").value().has_value());
    CHECK(store.read_index(t.i2).value() == index_bytes(store.read_manifest(t.m2).value(), "2.0"));

    // retiring v1 do serwowania do retire_after = 1040, potem 410.
    CHECK(store.servable_version("gog:1207664663", t.i1, 1039).value().version_id == t.v1);
    const auto expired = store.servable_version("gog:1207664663", t.i1, 1040).value();
    CHECK(expired.package_known);
    CHECK_FALSE(expired.version_id.has_value());
    CHECK_FALSE(store.servable_version("gog:2", t.i1, 0).value().package_known);
    CHECK(store.manifest_servable(t.m1, 1039).value());
    CHECK_FALSE(store.manifest_servable(t.m1, 1040).value());
    CHECK(store.manifest_servable(t.m2, 1040).value());

    const auto chunk = store.find_chunk(crypto::sha256("gamma")).value();
    REQUIRE(chunk.has_value());
    auto file = store.open_chunk(*chunk).value();
    std::string bytes(file.csize, '\0');
    REQUIRE(file.in->read(bytes.data(), static_cast<std::streamsize>(bytes.size())));
    CHECK(bytes == "gamma");

    const std::string i1_hex = crypto::to_hex(t.i1);
    const std::string i2_hex = crypto::to_hex(t.i2);
    const auto r = store.check_updates({{"gog:1207664663", i1_hex}, {"gog:5", i1_hex}}).value();
    CHECK(r.changed == std::vector<api::PackageVersionRef>{{"gog:1207664663", i2_hex}});
    CHECK(r.gone == std::vector<std::string>{"gog:5"});
    const auto same = store.check_updates({{"gog:1207664663", i2_hex}}).value();
    CHECK(same.changed.empty());
    CHECK(same.gone.empty());
}

TEST_CASE("ContentStore: revoke now od razu wylacza wersje i przywraca poprzednia (R3-13, T-86)",
          "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);

    REQUIRE(store.revoke_now(t.v2, 50).has_value());
    CHECK(state_of(db, t.v2) == "retired");
    CHECK(state_of(db, t.v1) == "current");
    CHECK_FALSE(store.servable_version("gog:1207664663", t.i2, 50).value().version_id.has_value());
    CHECK(store.current_index("gog:1207664663").value() == t.i1);
    // Przywrócona wersja nie wygasa po starym retire_after.
    CHECK(store.servable_version("gog:1207664663", t.i1, 999'999).value().version_id == t.v1);

    REQUIRE(store.revoke_now(t.v1, 60).has_value());
    CHECK_FALSE(store.current_index("gog:1207664663").value().has_value());
    const auto r = store.check_updates({{"gog:1207664663", crypto::to_hex(t.i1)}}).value();
    CHECK(r.gone == std::vector<std::string>{"gog:1207664663"});

    CHECK(code_of(store.revoke_now(9999, 70)) == ContentErrc::invalid);
}

TEST_CASE("ContentStore: retire_package i ponowny commit wersji retiring (powrot, ponowne pobranie)",
          "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    REQUIRE(store.commit_version(t.v1, 50, 1000).has_value());  // powrót do poprzedniego buildu
    CHECK(state_of(db, t.v1) == "current");
    CHECK(state_of(db, t.v2) == "retiring");
    CHECK(store.servable_version("gog:1207664663", t.i1, 999'999).value().version_id == t.v1);

    REQUIRE(store.retire_package("gog:1207664663", 60, 1000).has_value());  // usunięcie z magazynu
    CHECK(state_of(db, t.v1) == "retiring");
    CHECK_FALSE(store.current_index("gog:1207664663").value().has_value());
    CHECK(store.servable_version("gog:1207664663", t.i1, 1000).value().version_id == t.v1);  // łaska
    CHECK_FALSE(store.servable_version("gog:1207664663", t.i1, 2000).value().version_id.has_value());

    REQUIRE(store.commit_version(t.v1, 70, 1000).has_value());  // ponowne pobranie tego samego buildu
    CHECK(state_of(db, t.v1) == "current");
    CHECK(store.current_index("gog:1207664663").value() == t.i1);
    REQUIRE(store.revoke_now(t.v1, 80).has_value());
    CHECK(code_of(store.commit_version(t.v1, 90, 1000)) == ContentErrc::invalid);  // wycofana nie wraca
}

TEST_CASE("8-45: poprzednia wersja zostaje do nastepnej aktualizacji, starsza znika", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    const std::string id = "gog:1207664663";
    constexpr std::int64_t kLater = 9'000'000'000'000;
    REQUIRE(store.commit_version(t.v1, 50, 1000, true).has_value());  // v2 = poprzednia bez terminu
    CHECK(store.previous_version(id).value()->id == t.v2);
    CHECK(store.servable_version(id, t.i2, kLater).value().version_id == t.v2);
    REQUIRE(store.commit_version(t.v2, 60, 1000, true).has_value());  // teraz poprzednią jest v1
    CHECK(store.previous_version(id).value()->id == t.v1);
    REQUIRE(store.retire_package(id, 70, 1000).has_value());
    REQUIRE(store.commit_version(t.v2, 80, 1000, true).has_value());  // v1 przestaje być trzymana
    CHECK_FALSE(store.servable_version(id, t.i1, kLater).value().version_id.has_value());
    CHECK_FALSE(store.previous_version("gog:5").value().has_value());
}

TEST_CASE("ContentStore: indeks zmieniony na dysku nie jest serwowany", "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    const std::string hex = crypto::to_hex(t.i2);
    {
        std::ofstream out(dir.path() / "store" / "indexes" / hex.substr(0, 2) / (hex + ".json"),
                          std::ios::binary | std::ios::app);
        out << " ";
    }
    CHECK(code_of(store.read_index(t.i2)) == ContentErrc::io_error);
    CHECK(code_of(store.read_index(crypto::sha256("brak"))) == ContentErrc::io_error);
}

namespace {

bool chunk_file(const testing::TempDir& dir, const std::string& content) {
    const std::string h = crypto::to_hex(crypto::sha256(content));
    return std::filesystem::exists(dir.path() / "store" / "chunks" / h.substr(0, 2) / h.substr(2, 2) / h);
}

bool chunk_row(ContentStore& store, const std::string& content) {
    return store.find_chunk(crypto::sha256(content)).value().has_value();
}

// Pełny przebieg GC paczkami po `batch`.
void gc_all(ContentStore& store, es::srv::domain::UnixMs now, std::size_t batch = 1000) {
    GcRun run = store.gc_freeze(now).value();
    while (auto next = store.gc_delete(run, batch).value()) {
        run = *next;
    }
    REQUIRE(store.remove_stray_chunks(store.old_chunk_files()).has_value());
    REQUIRE(store.gc_finish(run.run_id, now).has_value());
}

}  // namespace

TEST_CASE("GC: wygasla retiring znika z plikami, current i staging zostaja", "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    put_raw(store, "delta");
    const std::string m3 = manifest_bytes({file_of("a.bin", {"delta"})});
    REQUIRE(store.put_manifest(m3).has_value());
    const auto v3 = store.stage_version(index_bytes(m3, "3.0"), "gog:1207664663", "Gra", 50).value();

    gc_all(store, 1039);  // v1 jeszcze w okresie łaski
    CHECK(chunk_row(store, "alpha"));
    CHECK(state_of(db, t.v1) == "retiring");

    gc_all(store, 1040);
    CHECK(state_of(db, t.v1) == "retired");
    CHECK(state_of(db, v3) == "staging");
    for (const char* gone : {"alpha", "beta"}) {
        CHECK_FALSE(chunk_row(store, gone));
        CHECK_FALSE(chunk_file(dir, gone));
    }
    for (const char* kept : {"gamma", "delta"}) {
        CHECK(chunk_row(store, kept));
        CHECK(chunk_file(dir, kept));
    }
    CHECK(code_of(store.read_manifest(t.m1)) == ContentErrc::io_error);
    CHECK(store.read_manifest(t.m2).has_value());
    CHECK(code_of(store.read_index(t.i1)) == ContentErrc::io_error);
    CHECK(store.read_index(t.i2).has_value());
    CHECK_FALSE(
        std::filesystem::exists(dir.path() / "store" / "chunksets" / (std::to_string(t.v1) + ".bin")));

    auto s = db.prepare("SELECT COUNT(*) FROM gc_runs WHERE phase = 'done' AND finished_at = 1040");
    REQUIRE(s.has_value());
    REQUIRE(s->step().value());
    CHECK(s->column_int(0) == 1);
}

TEST_CASE("8-102: wersja usunieta przez GC wraca po ponownym zapisie, takze w trakcie przebiegu",
          "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    const std::string m1 = manifest_bytes({file_of("a.bin", {"alpha", "beta"})});
    const std::string i1 = index_bytes(m1, "1.0");
    CHECK(store.gc_preview(1039).value().count == 0);
    const auto preview = store.gc_preview(1040).value();
    REQUIRE(preview.items.size() == 1);
    CHECK(preview.count == 1);
    CHECK(preview.items[0].label == "1.0");
    CHECK(preview.items[0].replaced);

    GcRun run = store.gc_freeze(1040).value();
    REQUIRE(state_of(db, t.v1) == "retired");
    // Zegar pobierania sprzed początku przebiegu nie odbiera ochrony.
    for (const char* c : {"alpha", "beta"}) {
        put_raw(store, c);
    }
    REQUIRE(store.put_manifest(m1).has_value());
    REQUIRE(store.stage_version(i1, "gog:1207664663", "Gra", 5).value() == t.v1);
    REQUIRE(store.commit_version(t.v1, 1041, 10).has_value());
    while (auto next = store.gc_delete(run, 1).value()) {
        run = *next;
    }
    REQUIRE(store.gc_finish(run.run_id, 1042).has_value());
    CHECK(state_of(db, t.v1) == "current");
    CHECK(chunk_file(dir, "alpha"));
    CHECK(store.read_manifest(t.m1).has_value());

    gc_all(store, 5000);  // v2 znika w całości i wraca
    CHECK_FALSE(chunk_file(dir, "gamma"));
    const std::string i2 = index_bytes(manifest_bytes({file_of("a.bin", {"gamma"})}), "2.0");
    CHECK(code_of(store.stage_version(i2, "gog:1207664663", "Gra", 5001)) == ContentErrc::missing);
    put_raw(store, "gamma");
    REQUIRE(store.put_manifest(manifest_bytes({file_of("a.bin", {"gamma"})})).has_value());
    REQUIRE(store.stage_version(i2, "gog:1207664663", "Gra", 5002).value() == t.v2);
    REQUIRE(store.commit_version(t.v2, 5003, 10).has_value());
    CHECK(store.read_index(t.i2).has_value());
    CHECK(store.chunk_set(t.v2).has_value());

    REQUIRE(store.revoke_now(t.v2, 5004).has_value());  // wycofana nie wraca
    CHECK(code_of(store.stage_version(i2, "gog:1207664663", "Gra", 5005)) == ContentErrc::invalid);
}

TEST_CASE("GC: chunk wspoldzielony z biezaca wersja zostaje", "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    for (const char* c : {"alpha", "beta"}) {
        put_raw(store, c);
    }
    const std::string m1 = manifest_bytes({file_of("a.bin", {"alpha", "beta"})});
    const std::string m2 = manifest_bytes({file_of("a.bin", {"alpha"})});
    REQUIRE(store.put_manifest(m1).has_value());
    REQUIRE(store.put_manifest(m2).has_value());
    const auto v1 = store.stage_version(index_bytes(m1, "1.0"), "gog:1207664663", "Gra", 10).value();
    REQUIRE(store.commit_version(v1, 10, 5).has_value());
    const auto v2 = store.stage_version(index_bytes(m2, "2.0"), "gog:1207664663", "Gra", 20).value();
    REQUIRE(store.commit_version(v2, 20, 5).has_value());

    gc_all(store, 100);
    CHECK(chunk_file(dir, "alpha"));
    CHECK_FALSE(chunk_file(dir, "beta"));
}

TEST_CASE("GC: dzierzawa odczytu chroni chunk, nastepny przebieg go usuwa (R3-13, T-87)",
          "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);
    REQUIRE(store.revoke_now(t.v2, 50).has_value());  // v1 znów current
    REQUIRE(store.revoke_now(t.v1, 60).has_value());  // nic do serwowania

    {
        const ChunkLease reading = store.lease(crypto::sha256("gamma"));
        gc_all(store, 70);
        CHECK(chunk_row(store, "gamma"));
        CHECK(chunk_file(dir, "gamma"));
        CHECK_FALSE(chunk_file(dir, "alpha"));
    }
    gc_all(store, 80);
    CHECK_FALSE(chunk_row(store, "gamma"));
    CHECK_FALSE(chunk_file(dir, "gamma"));
}

TEST_CASE("GC: wersja dodana po zamrozeniu chroni swoj chunk; wznowienie paczkami", "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    const TwoVersions t = two_versions(store);

    GcRun run = store.gc_freeze(2000).value();  // alpha, beta, m1 na liście
    CHECK(run.position == 0);
    CHECK(run.max_version_id == t.v2);
    // Nowa wersja korzysta z alpha, zanim GC ją usunie.
    const std::string m3 = manifest_bytes({file_of("x.bin", {"alpha"})});
    REQUIRE(store.put_manifest(m3).has_value());
    REQUIRE(store.stage_version(index_bytes(m3, "3.0"), "gog:1207664663", "Gra", 2001).has_value());

    int batches = 0;
    while (auto next = store.gc_delete(run, 1).value()) {
        CHECK(next->position == run.position + 1);
        run = *next;
        ++batches;
    }
    CHECK(batches == 2);  // trzy wpisy po jednym: dwie paczki „jest dalej”, trzecia kończy
    REQUIRE(store.gc_finish(run.run_id, 2002).has_value());
    CHECK(chunk_file(dir, "alpha"));
    CHECK_FALSE(chunk_file(dir, "beta"));
    CHECK(chunk_file(dir, "gamma"));
}

TEST_CASE("GC 5c-41 AUD-06: usuwa stare pliki bez wiersza w bazie, zostawia swieze", "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    (void)two_versions(store);
    const std::string old_hex = crypto::to_hex(crypto::sha256("stary-sierota"));
    const std::string fresh_hex = crypto::to_hex(crypto::sha256("swiezy-sierota"));
    const auto old_p =
        dir.path() / "store" / "chunks" / old_hex.substr(0, 2) / old_hex.substr(2, 2) / old_hex;
    const auto fresh_p =
        dir.path() / "store" / "chunks" / fresh_hex.substr(0, 2) / fresh_hex.substr(2, 2) / fresh_hex;
    std::filesystem::create_directories(old_p.parent_path());
    std::filesystem::create_directories(fresh_p.parent_path());
    std::ofstream(old_p, std::ios::binary) << "stary";
    std::ofstream(fresh_p, std::ios::binary) << "swiezy";
    std::filesystem::last_write_time(old_p,
                                     std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));

    gc_all(store, 3000);
    CHECK_FALSE(std::filesystem::exists(old_p));
    CHECK(std::filesystem::exists(fresh_p));
    CHECK(chunk_file(dir, "gamma"));
}

TEST_CASE("ContentStore 5d-21: chunk GOG zapisany bez wymuszenia - pelna tresc, bez plikow tymczasowych",
          "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    store.set_gog_root(dir.path() / "gog");
    const std::string text = "tresc chunka";
    const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    const auto md5c = crypto::md5(text);
    REQUIRE(store.write_gog_chunk(md5c, raw).has_value());
    REQUIRE(store.write_gog_chunk(md5c, raw).has_value());               // nadpisanie tą samą treścią
    REQUIRE(store.write_gog_file("manifests/x.json", raw).has_value());  // plik pomocniczy z wymuszeniem
    CHECK(testing::read_file(dir.path() / "gog" / ContentStore::gog_chunk_rel(md5c)) == text);
    CHECK(testing::read_file(dir.path() / "gog" / "manifests" / "x.json") == text);
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir.path() / "gog")) {
        CHECK(e.path().filename().string().find(".tmp-") == std::string::npos);
    }
}

TEST_CASE("ContentStore 5d-13: record_gog_chunks - paczka w jednej transakcji, powtorka bez bledu",
          "[fast][content]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    store.set_gog_root(dir.path() / "gog");
    std::vector<GogChunk> chunks;
    for (const std::string text : {"pierwszy", "drugi", "trzeci"}) {
        uLongf csize = compressBound(static_cast<uLong>(text.size()));
        std::string packed(csize, '\0');
        REQUIRE(compress(reinterpret_cast<Bytef*>(packed.data()), &csize,
                         reinterpret_cast<const Bytef*>(text.data()),
                         static_cast<uLong>(text.size())) == Z_OK);
        packed.resize(csize);
        const auto checked = ContentStore::verify_gog_chunk(
            {reinterpret_cast<const std::uint8_t*>(packed.data()), packed.size()}, crypto::md5(packed),
            text.size(), std::nullopt);
        REQUIRE(checked.has_value());
        REQUIRE(store
                    .write_gog_chunk(crypto::md5(packed),
                                     {reinterpret_cast<const std::uint8_t*>(packed.data()), packed.size()})
                    .has_value());
        chunks.push_back(*checked);
    }
    CHECK(store.record_gog_chunks({}, 5).has_value());
    REQUIRE(store.record_gog_chunks(chunks, 5).has_value());
    REQUIRE(store.record_gog_chunks(chunks, 6).has_value());  // istniejące: bez zmian (DO NOTHING)
    for (const GogChunk& c : chunks) {
        const auto found = store.find_chunk(c.sha256).value();
        REQUIRE(found.has_value());
        CHECK(store.find_gog_chunk(c.md5c, c.csize, c.size).value() == c.sha256);
    }

    // 7-23: po nagłym wyłączeniu do sprawdzenia wracają tylko chunki z końca pracy.
    REQUIRE(store.mark_verified(std::vector{chunks[0].sha256}, 1000).has_value());
    REQUIRE(store.mark_verified(std::vector{chunks[1].sha256}, 1990).has_value());
    REQUIRE(store.mark_verified(std::vector{chunks[2].sha256}, 2000).has_value());
    CHECK(store.gog_verify_batch(1, 10, 1U << 20U).value().empty());
    CHECK(store.recheck_last_gog_chunks(10).value() == 2);
    CHECK(store.gog_verify_batch(1, 10, 1U << 20U).value().size() == 2);
}

TEST_CASE("GC: lease_stored chroni sfc_parts przed usunieciem", "[fast][content][gc]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);

    // The slice must actually belong to the bytes of its container.
    const std::string c_part = "container-part";
    const std::string slice_data = c_part.substr(0, 5);
    const auto gog_root = dir.path() / "gog";
    store.set_gog_root(gog_root);
    uLongf csize = compressBound(static_cast<uLong>(c_part.size()));
    std::string packed(csize, '\0');
    REQUIRE(compress(reinterpret_cast<Bytef*>(packed.data()), &csize,
                     reinterpret_cast<const Bytef*>(c_part.data()),
                     static_cast<uLong>(c_part.size())) == Z_OK);
    packed.resize(csize);
    const auto md5c = crypto::md5(packed);
    const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(packed.data()),
                                            packed.size()};
    const auto checked = ContentStore::verify_gog_chunk(raw, md5c, c_part.size(), std::nullopt);
    REQUIRE(checked.has_value());
    REQUIRE(store.write_gog_chunk(md5c, raw).has_value());
    REQUIRE(store.record_gog_chunk(*checked, 0).has_value());
    const auto chunk_path = gog_root / ContentStore::gog_chunk_rel(md5c);
    const crypto::Sha256Digest c_sha = checked->sha256;
    const crypto::Sha256Digest s_sha = crypto::sha256(slice_data);
    REQUIRE(store
                .record_sfc(c_sha, c_part.size(), std::span<const crypto::Sha256Digest>(&c_sha, 1),
                            std::vector<SfcSlice>{{s_sha, 0, slice_data.size()}})
                .has_value());

    const auto slice = store.find_chunk(s_sha).value();
    REQUIRE(slice.has_value());
    REQUIRE(slice->location == api::ChunkLocation::sfc_slice);
    REQUIRE(slice->sfc_parts.size() == 1);

    {
        const ChunkLease hold = store.lease_stored(*slice);
        gc_all(store, 4000);
        CHECK(chunk_row(store, c_part));
        CHECK(std::filesystem::exists(chunk_path));
    }
    gc_all(store, 4010);
    CHECK_FALSE(chunk_row(store, c_part));
    CHECK_FALSE(std::filesystem::exists(chunk_path));
}

TEST_CASE("8-32: rozmiar gry GOG na liscie zmienia sie z wersja pakietu", "[fast][content][library]") {
    const testing::TempDir dir;
    Database db = migrated();
    ContentStore store(dir.path() / "store", db);
    LibraryStore library(db);
    es::srv::domain::Game g;
    g.title = g.sort_title = "Gra";
    REQUIRE(library.save_game(g, "1207664663").has_value());
    const auto now = [&] { return library.snapshot(0, 10).value().front(); };
    CHECK_FALSE(now().size.has_value());
    for (const char* c : {"alpha", "beta", "gamma"}) {
        put_raw(store, c);
    }
    const std::string m1 = manifest_bytes({file_of("a.bin", {"alpha", "beta"})});
    const std::string m2 = manifest_bytes({file_of("a.bin", {"gamma"})});
    REQUIRE(store.put_manifest(m1).has_value());
    REQUIRE(store.put_manifest(m2).has_value());
    const auto v1 = store.stage_version(index_bytes(m1, "1.0"), "gog:1207664663", "Gra", 10).value();
    auto rev = now().rev;
    const auto changed = [&] { return std::exchange(rev, now().rev) < rev; };
    REQUIRE(store.commit_version(v1, 20, 1000).has_value());
    CHECK(now().size == 9);
    CHECK(changed());
    const auto v2 = store.stage_version(index_bytes(m2, "2.0"), "gog:1207664663", "Gra", 30).value();
    REQUIRE(store.commit_version(v2, 40, 1000).has_value());
    CHECK(now().size == 5);
    CHECK(changed());
    REQUIRE(store.revoke_now(v2, 50).has_value());  // wraca poprzednia wersja
    CHECK(now().size == 9);
    CHECK(changed());
    REQUIRE(store.retire_package("gog:1207664663", 60, 1000).has_value());
    CHECK_FALSE(now().size.has_value());
    CHECK(changed());
}
