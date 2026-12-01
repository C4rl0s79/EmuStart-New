// Magazyn treści pakietów (ADR 0003, ADR 0016): chunki sprawdzane przed zapisem, komplet treści wersji,
// stany wersji i ChunkSet.
#include "temp_dir.hpp"

#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <fstream>
#include <string>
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
