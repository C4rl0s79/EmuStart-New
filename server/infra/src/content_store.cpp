#include "es/srv/infra/content_store.hpp"

#include "atomic_file.hpp"
#include "store_util.hpp"

#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"

#include <boost/json/parse.hpp>
#include <boost/json/serialize.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <utility>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::run;
using domain::Id;
using domain::UnixMs;
using Digest = crypto::Sha256Digest;

constexpr std::uintmax_t kMaxDocumentBytes = std::uintmax_t{64} << 20U;
constexpr std::uintmax_t kMaxChunkSetBytes = std::uintmax_t{manifest::kMaxChunks} * sizeof(Digest);

std::unexpected<ContentError> fail(ContentErrc code, std::string message) {
    return std::unexpected(ContentError{code, std::move(message)});
}

std::unexpected<ContentError> fail(const manifest::ManifestError& e) {
    return fail(ContentErrc::invalid, std::string(manifest::to_string(e.code)) + ": " + e.detail);
}

ContentError from_db(DbError e) {
    return ContentError{ContentErrc::db_error, std::move(e.message)};
}

std::span<const std::byte> bytes_of(const Digest& d) noexcept {
    return std::as_bytes(std::span(d));
}

std::string hex_of(const Digest& d) {
    return crypto::to_hex(d);
}

std::filesystem::path chunk_rel(const Digest& d) {
    const std::string h = hex_of(d);
    return std::filesystem::path("chunks") / h.substr(0, 2) / h.substr(2, 2) / h;
}

std::filesystem::path document_rel(std::string_view kind, const Digest& d) {
    const std::string h = hex_of(d);
    return std::filesystem::path(kind) / h.substr(0, 2) / (h + ".json");
}

std::filesystem::path chunk_set_rel(Id version_id) {
    return std::filesystem::path("chunksets") / (std::to_string(version_id) + ".bin");
}

std::span<const std::uint8_t> as_u8(std::string_view s) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT(*-reinterpret-cast)
}

// Plik zapisany atomowo, chyba że już jest (nazwa z hasha treści).
ContentResult<void> store_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        return {};
    }
    std::filesystem::create_directories(path.parent_path(), ec);
    if (detail::write_file_atomic(path, bytes) != detail::AtomicWrite::ok) {
        return fail(ContentErrc::io_error, "zapis pliku magazynu nie powiódł się");
    }
    return {};
}

std::optional<std::string> read_file(const std::filesystem::path& path, std::uintmax_t max_bytes) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uintmax_t>(size) > max_bytes) {
        return std::nullopt;
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(bytes.data(), size)) {
        return std::nullopt;
    }
    return bytes;
}

DbResult<bool> has_row(Database& db, Sql sql, const Digest& sha) {
    auto s = db.prepare(sql);
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(sha)));
    return first_row(s);
}

}  // namespace

// ------------------------------------------------------------------------------------------------ ChunkSet

ContentResult<Digest> ChunkSet::write(const std::filesystem::path& file, std::vector<Digest> keys) {
    std::ranges::sort(keys);
    const auto dup = std::ranges::unique(keys);
    keys.erase(dup.begin(), dup.end());
    std::vector<std::uint8_t> bytes(keys.size() * sizeof(Digest));
    if (!keys.empty()) {
        std::memcpy(bytes.data(), keys.data(), bytes.size());
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (detail::write_file_atomic(file, bytes) != detail::AtomicWrite::ok) {
        return fail(ContentErrc::io_error, "zapis ChunkSet nie powiódł się");
    }
    return crypto::sha256(std::span<const std::uint8_t>(bytes));
}

ContentResult<ChunkSet> ChunkSet::open(const std::filesystem::path& file, const Digest& expected) {
    const auto bytes = read_file(file, kMaxChunkSetBytes);
    if (!bytes) {
        return fail(ContentErrc::io_error, "brak pliku ChunkSet");
    }
    if (bytes->size() % sizeof(Digest) != 0 || crypto::sha256(*bytes) != expected) {
        return fail(ContentErrc::invalid, "ChunkSet zmieniony na dysku");
    }
    ChunkSet set;
    set.keys_.resize(bytes->size() / sizeof(Digest));
    if (!set.keys_.empty()) {
        std::memcpy(set.keys_.data(), bytes->data(), bytes->size());
    }
    // Ściśle rosnące: wyszukiwanie binarne wymaga porządku, a duplikat znaczy plik spoza `write`.
    if (std::ranges::adjacent_find(set.keys_, std::greater_equal<>{}) != set.keys_.end()) {
        return fail(ContentErrc::invalid, "ChunkSet nieposortowany");
    }
    return set;
}

bool ChunkSet::contains(const Digest& sha) const noexcept {
    return std::ranges::binary_search(keys_, sha);
}

// -------------------------------------------------------------------------------------------- ContentStore

ContentResult<void> ContentStore::put_chunk(const manifest::Chunk& chunk,
                                            std::span<const std::uint8_t> stored) {
    if (stored.size() != chunk.csize) {
        return fail(ContentErrc::invalid, "rozmiar chunka niezgodny z csize");
    }
    if (auto data = manifest::verify_chunk(chunk, stored); !data) {
        return fail(data.error());
    }
    ES_TRY(store_file(dir_ / chunk_rel(chunk.sha256), stored));
    auto s = db_->prepare(
        "INSERT INTO chunks(sha256, size, csize, comp, loc_kind) VALUES(?1, ?2, ?3, ?4, 'store') "
        "ON CONFLICT(sha256) DO NOTHING");
    const auto put = [&]() -> DbResult<void> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(chunk.sha256)));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(chunk.size)));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(chunk.csize)));
        ES_TRY(s->bind_text(4, api::to_string(chunk.comp)));
        return run(s);
    };
    return put().transform_error(from_db);
}

ContentResult<Digest> ContentStore::put_manifest(std::string_view canonical) {
    auto m = manifest::parse_manifest(canonical);
    if (!m) {
        return fail(m.error());
    }
    std::vector<Digest> shas;
    for (const manifest::File& f : m->files) {
        for (const manifest::Chunk& c : f.chunks) {
            shas.push_back(c.sha256);
        }
    }
    std::ranges::sort(shas);
    const auto dup = std::ranges::unique(shas);
    shas.erase(dup.begin(), dup.end());
    for (const Digest& sha : shas) {
        auto found = has_row(*db_, "SELECT 1 FROM chunks WHERE sha256 = ?1", sha);
        if (!found) {
            return std::unexpected(from_db(std::move(found.error())));
        }
        if (!*found) {
            return fail(ContentErrc::missing, "brak chunka " + hex_of(sha));
        }
    }
    const Digest sha = manifest::document_hash(canonical);
    const std::filesystem::path rel = document_rel("manifests", sha);
    ES_TRY(store_file(dir_ / rel, as_u8(canonical)));
    auto s = db_->prepare(
        "INSERT INTO manifests(sha256, files, size, chunks, rel_path) VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(sha256) DO NOTHING");
    const auto put = [&]() -> DbResult<void> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(sha)));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(m->files.size())));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(m->size)));
        ES_TRY(s->bind_int(4, static_cast<std::int64_t>(m->chunks_total)));
        ES_TRY(s->bind_text(5, rel.generic_string()));
        return run(s);
    };
    ES_TRY(put().transform_error(from_db));
    return sha;
}

ContentResult<Id> ContentStore::stage_version(std::string_view canonical_index, std::string_view package_id,
                                              std::string_view title, UnixMs now) {
    auto index = manifest::parse_index(canonical_index);
    if (!index) {
        return fail(index.error());
    }
    if (auto ok = manifest::check_index_package(*index, package_id); !ok) {
        return fail(ok.error());
    }
    const Digest index_sha = manifest::document_hash(canonical_index);
    {
        auto s = db_->prepare("SELECT id FROM package_versions WHERE index_sha256 = ?1");
        const auto existing = [&]() -> DbResult<std::optional<Id>> {
            ES_TRY(s);
            ES_TRY(s->bind_blob(1, bytes_of(index_sha)));
            auto row = first_row(s);
            ES_TRY(row);
            return *row ? std::optional<Id>(s->column_int(0)) : std::nullopt;
        }();
        if (!existing) {
            return std::unexpected(from_db(existing.error()));
        }
        if (*existing) {
            return **existing;
        }
    }

    // Komplet treści: każdy manifest jest w magazynie i zgadza się z wpisem indeksu (hash, klucz, rozmiary).
    std::vector<Digest> chunks;
    for (const manifest::IndexUnit& unit : index->units) {
        auto known = has_row(*db_, "SELECT 1 FROM manifests WHERE sha256 = ?1", unit.manifest);
        if (!known) {
            return std::unexpected(from_db(std::move(known.error())));
        }
        const auto bytes = *known
                               ? read_file(dir_ / document_rel("manifests", unit.manifest), kMaxDocumentBytes)
                               : std::nullopt;
        if (!bytes) {
            return fail(ContentErrc::missing, "brak manifestu jednostki " + unit.key);
        }
        auto m = manifest::check_manifest_for_unit(*index, unit.key, *bytes);
        if (!m) {
            return fail(m.error());
        }
        for (const manifest::File& f : m->files) {
            for (const manifest::Chunk& c : f.chunks) {
                chunks.push_back(c.sha256);
            }
        }
    }
    ES_TRY(store_file(dir_ / document_rel("indexes", index_sha), as_u8(canonical_index)));

    const auto stage = [&]() -> ContentResult<Id> {
        auto tx = db_->begin();
        if (!tx) {
            return std::unexpected(from_db(tx.error()));
        }
        const auto rows = [&]() -> DbResult<Id> {
            auto pkg = db_->prepare(
                "INSERT INTO packages(id, kind, title) VALUES(?1, ?2, ?3) ON CONFLICT(id) DO NOTHING");
            ES_TRY(pkg);
            ES_TRY(pkg->bind_text(1, package_id));
            ES_TRY(pkg->bind_text(2, api::to_string(index->package_kind)));
            ES_TRY(pkg->bind_text(3, title));
            ES_TRY(run(pkg));
            auto ver = db_->prepare(
                "INSERT INTO package_versions(package_id, index_sha256, label, state, created_at) "
                "VALUES(?1, ?2, ?3, 'staging', ?4)");
            ES_TRY(ver);
            ES_TRY(ver->bind_text(1, package_id));
            ES_TRY(ver->bind_blob(2, bytes_of(index_sha)));
            ES_TRY(ver->bind_text(3, index->release_label));
            ES_TRY(ver->bind_int(4, now));
            ES_TRY(run(ver));
            const Id version_id = db_->last_insert_rowid();
            for (const manifest::IndexUnit& unit : index->units) {
                auto u = db_->prepare(
                    "INSERT INTO version_units(version_id, unit_key, manifest_sha256) VALUES(?1, ?2, ?3)");
                ES_TRY(u);
                ES_TRY(u->bind_int(1, version_id));
                ES_TRY(u->bind_text(2, unit.key));
                ES_TRY(u->bind_blob(3, bytes_of(unit.manifest)));
                ES_TRY(run(u));
            }
            return version_id;
        }();
        ES_TRY(rows.transform_error(from_db));
        auto set_sha = ChunkSet::write(dir_ / chunk_set_rel(*rows), std::move(chunks));
        ES_TRY(set_sha);
        boost::json::object source;
        source["chunkset_sha256"] = hex_of(*set_sha);
        auto upd = db_->prepare("UPDATE package_versions SET source_json = ?2 WHERE id = ?1");
        const auto set_source = [&]() -> DbResult<void> {
            ES_TRY(upd);
            ES_TRY(upd->bind_int(1, *rows));
            ES_TRY(upd->bind_text(2, boost::json::serialize(source)));
            return run(upd);
        };
        ES_TRY(set_source().transform_error(from_db));
        ES_TRY(tx->commit().transform_error(from_db));
        return *rows;
    };
    return stage();
}

ContentResult<void> ContentStore::commit_version(Id version_id, UnixMs now, UnixMs grace_ms) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(from_db(tx.error()));
    }
    auto sel = db_->prepare("SELECT package_id, state FROM package_versions WHERE id = ?1");
    const auto current = [&]() -> DbResult<std::optional<std::pair<std::string, std::string>>> {
        ES_TRY(sel);
        ES_TRY(sel->bind_int(1, version_id));
        auto row = first_row(sel);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        return std::pair{sel->column_text(0), sel->column_text(1)};
    }();
    ES_TRY(current.transform_error(from_db));
    if (!*current || (*current)->second != "staging") {
        return fail(ContentErrc::invalid, "wersja nie jest w stanie staging");
    }
    const std::string& package_id = (*current)->first;
    const auto apply = [&]() -> DbResult<void> {
        auto retire = db_->prepare(
            "UPDATE package_versions SET state = 'retiring', retire_after = ?2 "
            "WHERE package_id = ?1 AND state = 'current'");
        ES_TRY(retire);
        ES_TRY(retire->bind_text(1, package_id));
        ES_TRY(retire->bind_int(2, now + grace_ms));
        ES_TRY(run(retire));
        auto promote =
            db_->prepare("UPDATE package_versions SET state = 'current', committed_at = ?2 WHERE id = ?1");
        ES_TRY(promote);
        ES_TRY(promote->bind_int(1, version_id));
        ES_TRY(promote->bind_int(2, now));
        ES_TRY(run(promote));
        auto pkg = db_->prepare("UPDATE packages SET current_version_id = ?2 WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        ES_TRY(pkg->bind_int(2, version_id));
        return run(pkg);
    };
    ES_TRY(apply().transform_error(from_db));
    return tx->commit().transform_error(from_db);
}

ContentResult<std::optional<StoredChunk>> ContentStore::find_chunk(const Digest& sha) {
    auto s = db_->prepare("SELECT size, csize, comp, loc_kind FROM chunks WHERE sha256 = ?1");
    const auto found = [&]() -> DbResult<std::optional<StoredChunk>> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(sha)));
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        StoredChunk c;
        c.size = static_cast<std::uint64_t>(s->column_int(0));
        c.csize = static_cast<std::uint64_t>(s->column_int(1));
        c.comp = api::parse<api::ChunkCompression>(s->column_text(2)).value_or(api::ChunkCompression::none);
        c.location = api::parse<api::ChunkLocation>(s->column_text(3)).value_or(api::ChunkLocation::store);
        return c;
    }();
    ES_TRY(found.transform_error(from_db));
    std::optional<StoredChunk> out = *found;
    if (out && out->location == api::ChunkLocation::store) {
        out->path = dir_ / chunk_rel(sha);  // ścieżka zawsze z hasha, nigdy z bazy
    }
    return out;
}

ContentResult<ChunkSet> ContentStore::chunk_set(Id version_id) {
    auto s = db_->prepare("SELECT source_json FROM package_versions WHERE id = ?1");
    const auto source = [&]() -> DbResult<std::optional<std::string>> {
        ES_TRY(s);
        ES_TRY(s->bind_int(1, version_id));
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row || s->column_is_null(0)) {
            return std::nullopt;
        }
        return s->column_text(0);
    }();
    ES_TRY(source.transform_error(from_db));
    if (!*source) {
        return fail(ContentErrc::missing, "brak wersji albo jej ChunkSet");
    }
    std::error_code jec;
    const boost::json::value doc = boost::json::parse(**source, jec);
    const auto* hex = (!jec && doc.is_object()) ? doc.as_object().if_contains("chunkset_sha256") : nullptr;
    const auto expected = (hex != nullptr && hex->is_string())
                              ? crypto::sha256_from_hex(hex->as_string().c_str())
                              : std::nullopt;
    if (!expected) {
        return fail(ContentErrc::invalid, "niepoprawny hash ChunkSet w bazie");
    }
    return ChunkSet::open(dir_ / chunk_set_rel(version_id), *expected);
}

// ---------------------------------------------------------------------------------------------- serwowanie

namespace {

ContentResult<std::string> read_document(const std::filesystem::path& path, const Digest& sha) {
    auto bytes = read_file(path, kMaxDocumentBytes);
    if (!bytes) {
        return fail(ContentErrc::io_error, "brak pliku dokumentu");
    }
    if (manifest::document_hash(*bytes) != sha) {
        return fail(ContentErrc::io_error, "dokument zmieniony na dysku");
    }
    return std::move(*bytes);
}

}  // namespace

ContentResult<std::optional<Digest>> ContentStore::current_index(std::string_view package_id) {
    auto s = db_->prepare(
        "SELECT v.index_sha256 FROM packages p JOIN package_versions v ON v.id = p.current_version_id "
        "WHERE p.id = ?1 AND v.state = 'current'");
    const auto found = [&]() -> DbResult<std::optional<Digest>> {
        ES_TRY(s);
        ES_TRY(s->bind_text(1, package_id));
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        const std::vector<std::byte> blob = s->column_blob(0);
        Digest d{};
        if (blob.size() != d.size()) {
            return std::nullopt;
        }
        std::memcpy(d.data(), blob.data(), d.size());
        return d;
    }();
    return found.transform_error(from_db);
}

ContentResult<ContentStore::VersionLookup> ContentStore::servable_version(std::string_view package_id,
                                                                          const Digest& index_sha,
                                                                          UnixMs now) {
    const auto lookup = [&]() -> DbResult<VersionLookup> {
        VersionLookup out;
        auto pkg = db_->prepare("SELECT 1 FROM packages WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        auto known = first_row(pkg);
        ES_TRY(known);
        out.package_known = *known;
        if (!out.package_known) {
            return out;
        }
        auto ver = db_->prepare(
            "SELECT v.id FROM package_versions v WHERE v.package_id = ?1 AND v.index_sha256 = ?3 AND "
            "(v.state = 'current' OR (v.state = 'retiring' AND v.retire_after > ?2 AND v.revoked_at IS "
            "NULL))");
        ES_TRY(ver);
        ES_TRY(ver->bind_text(1, package_id));
        ES_TRY(ver->bind_int(2, now));
        ES_TRY(ver->bind_blob(3, bytes_of(index_sha)));
        auto row = first_row(ver);
        ES_TRY(row);
        if (*row) {
            out.version_id = ver->column_int(0);
        }
        return out;
    }();
    return lookup.transform_error(from_db);
}

ContentResult<bool> ContentStore::manifest_servable(const Digest& sha, UnixMs now) {
    auto s = db_->prepare(
        "SELECT 1 FROM version_units u JOIN package_versions v ON v.id = u.version_id "
        "WHERE u.manifest_sha256 = ?1 AND "
        "(v.state = 'current' OR (v.state = 'retiring' AND v.retire_after > ?2 AND v.revoked_at IS NULL)) "
        "LIMIT 1");
    const auto found = [&]() -> DbResult<bool> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(sha)));
        ES_TRY(s->bind_int(2, now));
        return first_row(s);
    }();
    return found.transform_error(from_db);
}

ContentResult<std::string> ContentStore::read_index(const Digest& sha) const {
    return read_document(dir_ / document_rel("indexes", sha), sha);
}

ContentResult<std::string> ContentStore::read_manifest(const Digest& sha) const {
    return read_document(dir_ / document_rel("manifests", sha), sha);
}

ContentResult<std::string> ContentStore::read_chunk(const StoredChunk& chunk) {
    if (chunk.location != api::ChunkLocation::store ||
        chunk.csize > manifest::max_zlib_csize(manifest::kMaxChunkSize)) {
        return fail(ContentErrc::missing, "chunk poza magazynem store");
    }
    auto bytes = read_file(chunk.path, chunk.csize);
    if (!bytes || bytes->size() != chunk.csize) {
        return fail(ContentErrc::io_error, "brak albo zły rozmiar pliku chunka");
    }
    return std::move(*bytes);
}

ContentResult<api::UpdateCheckResponse> ContentStore::check_updates(
    const std::vector<api::PackageVersionRef>& items) {
    api::UpdateCheckResponse out;
    for (const api::PackageVersionRef& item : items) {
        auto current = current_index(item.package);
        if (!current) {
            return std::unexpected(std::move(current.error()));
        }
        if (!*current) {
            out.gone.push_back(item.package);
        } else if (const std::string hex = hex_of(**current); hex != item.index_sha256) {
            out.changed.push_back(api::PackageVersionRef{item.package, hex});
        }
    }
    return out;
}

ContentResult<void> ContentStore::revoke_now(Id version_id, UnixMs now) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(from_db(tx.error()));
    }
    const auto apply = [&]() -> DbResult<bool> {
        auto sel = db_->prepare("SELECT package_id, state FROM package_versions WHERE id = ?1");
        ES_TRY(sel);
        ES_TRY(sel->bind_int(1, version_id));
        auto row = first_row(sel);
        ES_TRY(row);
        if (!*row) {
            return false;
        }
        const std::string package_id = sel->column_text(0);
        const bool was_current = sel->column_text(1) == "current";
        ES_TRY(sel->reset());
        auto retire = db_->prepare(
            "UPDATE package_versions SET state = 'retired', revoked_at = COALESCE(revoked_at, ?2) WHERE id = "
            "?1");
        ES_TRY(retire);
        ES_TRY(retire->bind_int(1, version_id));
        ES_TRY(retire->bind_int(2, now));
        ES_TRY(run(retire));
        if (!was_current) {
            return true;
        }
        auto prev = db_->prepare(
            "SELECT id FROM package_versions WHERE package_id = ?1 AND state = 'retiring' AND revoked_at IS "
            "NULL "
            "ORDER BY committed_at DESC, id DESC LIMIT 1");
        ES_TRY(prev);
        ES_TRY(prev->bind_text(1, package_id));
        auto has_prev = first_row(prev);
        ES_TRY(has_prev);
        std::optional<Id> restored;
        if (*has_prev) {
            restored = prev->column_int(0);
        }
        ES_TRY(prev->reset());
        if (restored) {
            auto promote = db_->prepare(
                "UPDATE package_versions SET state = 'current', retire_after = NULL WHERE id = ?1");
            ES_TRY(promote);
            ES_TRY(promote->bind_int(1, *restored));
            ES_TRY(run(promote));
        }
        auto pkg = db_->prepare("UPDATE packages SET current_version_id = ?2 WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        ES_TRY(restored ? pkg->bind_int(2, *restored) : pkg->bind_null(2));
        ES_TRY(run(pkg));
        return true;
    }();
    if (!apply) {
        return std::unexpected(from_db(apply.error()));
    }
    if (!*apply) {
        return fail(ContentErrc::invalid, "brak wersji");
    }
    return tx->commit().transform_error(from_db);
}

}  // namespace es::srv::infra
