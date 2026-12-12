#pragma once

// Publikacja wersji pakietu `gog:7` w serwerze testowym przez drugie połączenie SQLite i `ContentStore` (jak
// ingest).
#include "server_fixture.hpp"

#include "es/crypto/hash.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/infra/content_store.hpp"

#include <zlib.h>

#include <chrono>
#include <fstream>
#include <iterator>

namespace es_cli_test {

namespace mf = es::manifest;

struct TestFile {
    std::string path;
    std::vector<std::string> pieces;  // chunki po kolei
    bool zlib = false;                // chunki ostatni i co drugi od końca skompresowane
    bool keep = false;
    bool support = false;  // plik wsparcia GOG (`__support/` u klienta)
};

inline std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

inline std::vector<std::uint8_t> deflate(const std::string& s) {
    uLongf len = compressBound(static_cast<uLong>(s.size()));
    std::vector<std::uint8_t> out(len);
    REQUIRE(compress2(out.data(), &len, reinterpret_cast<const Bytef*>(s.data()),  // NOLINT: bajty
                      static_cast<uLong>(s.size()), 6) == Z_OK);
    out.resize(len);
    return out;
}

inline std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Nowa bieżąca wersja pakietu (domyślnie `gog:7`); poprzednia przechodzi w `retiring` z okresem łaski
// `grace_ms`. `gogr:<id>` publikowany jako redist; `requires_` = zależności gry.
inline void publish(Fixture& f, const std::vector<TestFile>& files, const std::string& label,
                    std::int64_t grace_ms = 60'000, const std::string& package_id = "gog:7",
                    const std::string& install_dir = "Gra", const std::vector<std::string>& requires_ = {}) {
    // Samo połączenie (busy_timeout): baza zmigrowana przez serwer, `open_and_migrate` przy działającym
    // serwerze potrafi dostać SQLITE_BUSY bez czekania.
    auto opened = es::db::Database::open(f.dir.path / "server" / "server.sqlite");
    INFO("baza serwera: " << (opened ? std::string("ok") : opened.error().message));
    REQUIRE(opened.has_value());
    es::srv::infra::ContentStore store(f.dir.path / "server" / "store", *opened);
    std::vector<mf::File> out;
    for (const TestFile& t : files) {
        mf::File fl;
        fl.path = t.path;
        std::string content;
        for (std::size_t i = 0; i < t.pieces.size(); ++i) {
            const std::string& piece = t.pieces[i];
            const bool z = t.zlib && (t.pieces.size() - i) % 2 == 1;
            const auto stored = z ? deflate(piece) : std::vector<std::uint8_t>(piece.begin(), piece.end());
            const mf::Chunk c{es::crypto::sha256(piece), content.size(), piece.size(), stored.size(),
                              z ? es::api::ChunkCompression::zlib : es::api::ChunkCompression::none};
            // Treść błędu w logu: test dwa razy padł tu na CI bez niej (podejrzenie: SQLITE_BUSY).
            const auto put = store.put_chunk(c, stored);
            INFO("put_chunk: " << (put ? std::string("ok") : put.error().message));
            REQUIRE(put.has_value());
            fl.chunks.push_back(c);
            content += piece;
        }
        fl.size = content.size();
        fl.sha256 = es::crypto::sha256(content);
        if (t.keep) {
            fl.flags.push_back(es::api::FileFlag::keep);
        }
        if (t.support) {
            fl.flags.push_back(es::api::FileFlag::support);
        }
        std::ranges::sort(fl.flags);
        out.push_back(std::move(fl));
    }
    const auto m = mf::make_manifest(mf::Unit{es::api::UnitKind::depot, "u"}, out);
    REQUIRE(m.has_value());
    const std::string mbytes = mf::serialize(*m);
    const auto pm = store.put_manifest(mbytes);
    INFO("put_manifest: " << (pm ? std::string("ok") : pm.error().message));
    REQUIRE(pm.has_value());
    mf::EsIndex x;
    x.package_kind =
        package_id.starts_with("gogr:") ? es::api::PackageKind::gog_redist : es::api::PackageKind::gog_game;
    x.package_id = package_id;
    x.requires_ = requires_;
    x.release_label = label;
    x.source_type = es::api::ReleaseSourceType::gog_build;
    x.source_fields["build_id"] = label;
    x.install_dir = install_dir;
    x.units = {mf::describe_unit(*m, mbytes)};
    const auto staged = store.stage_version(mf::serialize(x), package_id, install_dir, now_ms());
    INFO("stage_version: " << (staged ? std::string("ok") : staged.error().message));
    REQUIRE(staged.has_value());
    const auto committed = store.commit_version(*staged, now_ms(), grace_ms);
    INFO("commit_version: " << (committed ? std::string("ok") : committed.error().message));
    REQUIRE(committed.has_value());
}

}  // namespace es_cli_test
