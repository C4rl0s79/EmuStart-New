#include "es/srv/infra/content_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "store_util.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/storage/atomic_file.hpp"

#include <boost/json/parse.hpp>
#include <boost/json/serialize.hpp>
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>
#include <utility>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::run;
using domain::Id;
using domain::UnixMs;
using Digest = crypto::Sha256Digest;

constexpr std::uintmax_t kMaxDocumentBytes = manifest::kMaxDocumentBytes;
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

std::span<const std::byte> bytes_of(const crypto::Md5Digest& d) noexcept {
    return std::as_bytes(std::span(d));
}

Digest digest_of(const std::vector<std::byte>& blob) {
    Digest d{};
    if (blob.size() == d.size()) {
        std::memcpy(d.data(), blob.data(), d.size());
    }
    return d;
}

std::string hex_of(const Digest& d) {
    return crypto::to_hex(d);
}

std::filesystem::path chunk_rel(const Digest& d) {
    const std::string h = hex_of(d);
    return std::filesystem::path("chunks") / h.substr(0, 2) / h.substr(2, 2) / h;
}

std::filesystem::path md5_rel(const crypto::Md5Digest& d) {
    const std::string h = crypto::to_hex(d);
    return std::filesystem::path("chunks") / h.substr(0, 2) / h.substr(2, 2) / h;
}

crypto::Md5Digest md5_of(const std::vector<std::byte>& b) {
    crypto::Md5Digest d{};
    if (b.size() == d.size()) {
        std::memcpy(d.data(), b.data(), d.size());
    }
    return d;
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
    if (storage::write_file_atomic(path, bytes) != storage::AtomicWrite::ok) {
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

bool older_than_hour(const std::filesystem::path& path) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) == 0) {
        return false;
    }
    FILETIME now_ft{};
    GetSystemTimeAsFileTime(&now_ft);
    const auto to_u64 = [](FILETIME ft) noexcept {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32U) | ft.dwLowDateTime;
    };
    const std::uint64_t now_t = to_u64(now_ft);
    const std::uint64_t mod_t = to_u64(data.ftLastWriteTime);
    constexpr std::uint64_t kHourTicks = 3600ULL * 10'000'000ULL;
    return now_t > mod_t && (now_t - mod_t) >= kHourTicks;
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
    if (storage::write_file_atomic(file, bytes) != storage::AtomicWrite::ok) {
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

// ----------------------------------------------------------------------------------------------- ReadLeases

ChunkLease ReadLeases::acquire(const Digest& sha) {
    {
        const std::scoped_lock lock(mutex_);
        ++counts_[sha];
    }
    // Obiekt dzierżawy nie niesie danych; liczy się tylko jego czas życia (deleter zwalnia licznik).
    return {static_cast<const void*>(this), [this, sha](const void*) { release(sha); }};
}

void ReadLeases::release(const Digest& sha) noexcept {
    const std::scoped_lock lock(mutex_);
    if (const auto it = counts_.find(sha); it != counts_.end() && --it->second == 0) {
        counts_.erase(it);
    }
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

ContentResult<Digest> ContentStore::put_manifest(std::string_view canonical, bool root_files) {
    auto m = manifest::parse_manifest(canonical);
    if (!m) {
        return fail(m.error());
    }
    for (const manifest::File& f : m->files) {
        if (root_files) {
            break;
        }
        for (const manifest::Chunk& c : f.chunks) {
            auto found = find_chunk(c.sha256);
            if (!found) {
                return std::unexpected(std::move(found.error()));
            }
            if (!*found) {
                return fail(ContentErrc::missing, "brak chunka " + hex_of(c.sha256));
            }
            if ((*found)->size != c.size || (*found)->csize != c.csize || (*found)->comp != c.comp) {
                return fail(ContentErrc::invalid,
                            "chunk " + hex_of(c.sha256) + " opisany inaczej niż zapisany");
            }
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
    std::optional<Id> retired;
    {
        auto s = db_->prepare(
            "SELECT id, state = 'retired', revoked_at IS NOT NULL FROM package_versions WHERE index_sha256 = "
            "?1");
        const auto found = [&]() -> DbResult<bool> {
            ES_TRY(s);
            ES_TRY(s->bind_blob(1, bytes_of(index_sha)));
            return first_row(s);
        }();
        ES_TRY(found.transform_error(from_db));
        if (*found) {
            if (s->column_int(1) == 0) {
                return s->column_int(0);
            }
            if (s->column_int(2) != 0) {
                return fail(ContentErrc::invalid, "wersja wycofana");
            }
            retired = s->column_int(0);  // pliki usunął GC: wersja wraca z treścią zapisaną od nowa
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
            if (retired) {
                // `created_at` nie wcześniejsze niż początek GC: po nim `gc_delete` poznaje wersję do
                // ochrony.
                auto back = db_->prepare(
                    "UPDATE package_versions SET state = 'staging', retire_after = NULL, committed_at = "
                    "NULL, "
                    "created_at = MAX(?2, (SELECT COALESCE(MAX(started_at), 0) FROM gc_runs)) WHERE id = ?1");
                ES_TRY(back);
                ES_TRY(back->bind_int(1, *retired));
                ES_TRY(back->bind_int(2, now));
                ES_TRY(run(back));
                return *retired;
            }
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

namespace {

// Rozmiar gry GOG jest na liście klientów, więc zmiana obecnej wersji pakietu to zmiana gry.
DbResult<void> touch_package(Database& db, std::string_view package_id) {
    if (!package_id.starts_with("gog:")) {
        return {};
    }
    auto game = db.prepare("SELECT game_id FROM game_ext_ids WHERE source = 'gog' AND ext_id = ?1");
    ES_TRY(game);
    ES_TRY(game->bind_text(1, package_id.substr(4)));
    auto found = first_row(game);
    ES_TRY(found);
    return *found ? LibraryStore(db).touch_game(game->column_int(0)) : DbResult<void>{};
}

// Jedna reguła dla panelu („cofnij do …”) i dla `revoke_now`.
DbResult<std::optional<ContentStore::PreviousVersion>> previous_of(Database& db,
                                                                   std::string_view package_id) {
    auto st = db.prepare(
        "SELECT id, label FROM package_versions WHERE package_id = ?1 AND state = 'retiring' AND revoked_at "
        "IS NULL ORDER BY committed_at DESC, id DESC LIMIT 1");
    ES_TRY(st);
    ES_TRY(st->bind_text(1, package_id));
    auto row = first_row(st);
    ES_TRY(row);
    if (!*row) {
        return std::nullopt;
    }
    return ContentStore::PreviousVersion{st->column_int(0), st->column_text(1)};
}

}  // namespace

ContentResult<std::optional<ContentStore::PreviousVersion>> ContentStore::previous_version(
    std::string_view package_id) {
    return previous_of(*db_, package_id).transform_error(from_db);
}

ContentResult<void> ContentStore::commit_version(Id version_id, UnixMs now, UnixMs grace_ms,
                                                 bool keep_previous) {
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
    // `retiring` wraca do `current` (powrót do poprzedniego buildu albo ponowne pobranie usuniętej gry):
    // pliki są w magazynie do końca okresu łaski, a `stage_version` tego samego indeksu zwraca istniejącą
    // wersję.
    if (!*current || ((*current)->second != "staging" && (*current)->second != "retiring")) {
        return fail(ContentErrc::invalid, "wersja nie jest w stanie staging");
    }
    const std::string& package_id = (*current)->first;
    const auto apply = [&]() -> DbResult<void> {
        // Trzymana dotąd bez terminu przestaje być poprzednią.
        auto older = db_->prepare(
            "UPDATE package_versions SET retire_after = MIN(retire_after, ?2) "
            "WHERE package_id = ?1 AND state = 'retiring'");
        ES_TRY(older);
        ES_TRY(older->bind_text(1, package_id));
        ES_TRY(older->bind_int(2, now + grace_ms));
        ES_TRY(run(older));
        auto retire = db_->prepare(
            "UPDATE package_versions SET state = 'retiring', retire_after = ?2 "
            "WHERE package_id = ?1 AND state = 'current'");
        ES_TRY(retire);
        ES_TRY(retire->bind_text(1, package_id));
        ES_TRY(retire->bind_int(2, keep_previous ? std::numeric_limits<UnixMs>::max() : now + grace_ms));
        ES_TRY(run(retire));
        auto promote = db_->prepare(
            "UPDATE package_versions SET state = 'current', committed_at = ?2, retire_after = NULL "
            "WHERE id = ?1");
        ES_TRY(promote);
        ES_TRY(promote->bind_int(1, version_id));
        ES_TRY(promote->bind_int(2, now));
        ES_TRY(run(promote));
        auto pkg = db_->prepare("UPDATE packages SET current_version_id = ?2 WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        ES_TRY(pkg->bind_int(2, version_id));
        ES_TRY(run(pkg));
        return touch_package(*db_, package_id);
    };
    ES_TRY(apply().transform_error(from_db));
    return tx->commit().transform_error(from_db);
}

ContentResult<void> ContentStore::match_stored(std::vector<manifest::File>& files) {
    for (manifest::File& f : files) {
        for (manifest::Chunk& c : f.chunks) {
            auto found = find_chunk(c.sha256);
            if (!found) {
                return std::unexpected(std::move(found.error()));
            }
            if (!*found) {
                return fail(ContentErrc::missing, "brak chunka " + hex_of(c.sha256));
            }
            c.csize = (*found)->csize;
            c.comp = (*found)->comp;
        }
    }
    return {};
}

ContentResult<std::optional<StoredChunk>> ContentStore::find_chunk(const Digest& sha) {
    auto s = db_->prepare(
        "SELECT size, csize, comp, loc_kind, loc_sfc, loc_offset, loc_file_id FROM chunks WHERE sha256 = ?1");
    const auto found = [&]() -> DbResult<std::optional<StoredChunk>> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(sha)));
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        StoredChunk c;
        c.sha256 = sha;
        c.size = static_cast<std::uint64_t>(s->column_int(0));
        c.csize = static_cast<std::uint64_t>(s->column_int(1));
        c.comp = api::parse<api::ChunkCompression>(s->column_text(2)).value_or(api::ChunkCompression::none);
        c.location = api::parse<api::ChunkLocation>(s->column_text(3)).value_or(api::ChunkLocation::store);
        if (c.location == api::ChunkLocation::sfc_slice) {
            c.sfc = digest_of(s->column_blob(4));
            c.offset = static_cast<std::uint64_t>(s->column_int(5));
        } else if (c.location == api::ChunkLocation::root_file) {
            c.offset = static_cast<std::uint64_t>(s->column_int(5));
            c.file_object = s->column_int(6);
        }
        return c;
    }();
    ES_TRY(found.transform_error(from_db));
    std::optional<StoredChunk> out = *found;
    if (out && out->location == api::ChunkLocation::root_file) {
        auto q = db_->prepare(
            "SELECT r.path, p.rel_path, o.size, o.mtime_ns FROM file_objects o "
            "JOIN root_file_paths p ON p.object_id = o.id JOIN library_roots r ON r.id = p.root_id "
            "WHERE o.id = ?1 AND o.state = 'ok'");
        const auto where = [&]() -> DbResult<bool> {
            ES_TRY(q);
            ES_TRY(q->bind_int(1, out->file_object));
            auto row = first_row(q);
            ES_TRY(row);
            if (*row) {
                out->path = common::path_of(q->column_text(0)) / common::path_of(q->column_text(1));
                out->file_size = static_cast<std::uint64_t>(q->column_int(2));
                out->file_mtime_ns = q->column_int(3);
            }
            return *row;
        }();
        ES_TRY(where.transform_error(from_db));
        if (!*where) {
            return std::optional<StoredChunk>{};  // plik zmieniony albo brak: chunk nie jest serwowany
        }
        return out;
    }
    if (out && out->location == api::ChunkLocation::store) {
        out->path = dir_ / chunk_rel(sha);  // ścieżka zawsze z hasha, nigdy z bazy
    } else if (out && out->location == api::ChunkLocation::gog_chunk) {
        if (!gog_root_) {
            return std::optional<StoredChunk>{};  // brak magazynu GOG: chunka nie da się serwować
        }
        auto m = db_->prepare(
            "SELECT md5c FROM chunk_md5c WHERE sha256 = ?1 AND csize = ?2 AND size = ?3 LIMIT 1");
        const auto md5c = [&]() -> DbResult<std::optional<crypto::Md5Digest>> {
            ES_TRY(m);
            ES_TRY(m->bind_blob(1, bytes_of(sha)));
            ES_TRY(m->bind_int(2, static_cast<std::int64_t>(out->csize)));
            ES_TRY(m->bind_int(3, static_cast<std::int64_t>(out->size)));
            auto row = first_row(m);
            ES_TRY(row);
            return *row ? std::optional(md5_of(m->column_blob(0))) : std::nullopt;
        }();
        ES_TRY(md5c.transform_error(from_db));
        if (!*md5c) {
            return std::optional<StoredChunk>{};
        }
        out->path = *gog_root_ / md5_rel(**md5c);  // nazwa z md5c, katalog z konfiguracji
    } else if (out && out->location == api::ChunkLocation::sfc_slice) {
        if (!gog_root_) {
            return std::optional<StoredChunk>{};
        }
        auto q = db_->prepare("SELECT size, chunks FROM sfc_containers WHERE sha256 = ?1");
        std::vector<Digest> parts;
        const auto container = [&]() -> DbResult<bool> {
            ES_TRY(q);
            ES_TRY(q->bind_blob(1, bytes_of(out->sfc)));
            auto row = first_row(q);
            ES_TRY(row);
            if (!*row) {
                return false;
            }
            out->sfc_size = static_cast<std::uint64_t>(q->column_int(0));
            const std::vector<std::byte> blob = q->column_blob(1);
            parts.resize(blob.size() / sizeof(Digest));
            std::memcpy(parts.data(), blob.data(), parts.size() * sizeof(Digest));
            return true;
        }();
        ES_TRY(container.transform_error(from_db));
        if (!*container) {
            return std::optional<StoredChunk>{};
        }
        for (const Digest& p : parts) {
            auto part = find_chunk(p);
            ES_TRY(part);
            if (!*part || (*part)->location != api::ChunkLocation::gog_chunk) {
                return std::optional<StoredChunk>{};  // kontener niekompletny: wycinka nie da się serwować
            }
            out->sfc_parts.push_back(std::move(**part));
        }
    }
    return out;
}

ContentResult<manifest::EsManifest> ContentStore::single_manifest(Id version_id) {
    auto s = db_->prepare("SELECT manifest_sha256 FROM version_units WHERE version_id = ?1");
    const auto sha = [&]() -> DbResult<std::optional<Digest>> {
        ES_TRY(s);
        ES_TRY(s->bind_int(1, version_id));
        auto row = first_row(s);
        ES_TRY(row);
        return *row ? std::optional(digest_of(s->column_blob(0))) : std::nullopt;
    }();
    ES_TRY(sha.transform_error(from_db));
    if (!*sha) {
        return fail(ContentErrc::missing, "wersja bez manifestu");
    }
    auto bytes = read_manifest(**sha);
    ES_TRY(bytes);
    auto m = manifest::parse_manifest(*bytes);
    if (!m) {
        return fail(m.error());
    }
    return std::move(*m);
}

ContentResult<std::optional<StoredChunk>> ContentStore::find_rom_chunk(Id variant_id, std::string_view path,
                                                                       const Digest& file_sha256,
                                                                       const manifest::Chunk& chunk) {
    auto q = db_->prepare(
        "SELECT r.path, p.rel_path, o.size, o.mtime_ns, o.id FROM rom_files f "
        "JOIN file_objects o ON o.id = f.object_id JOIN root_file_paths p ON p.object_id = o.id "
        "JOIN library_roots r ON r.id = p.root_id "
        "WHERE f.variant_id = ?1 AND f.pkg_path = ?2 AND o.sha256 = ?3 AND o.state = 'ok'");
    const auto found = [&]() -> DbResult<std::optional<StoredChunk>> {
        ES_TRY(q);
        ES_TRY(q->bind_int(1, variant_id));
        ES_TRY(q->bind_text(2, path));
        ES_TRY(q->bind_blob(3, bytes_of(file_sha256)));
        auto row = first_row(q);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        StoredChunk c;
        c.sha256 = chunk.sha256;
        c.size = chunk.size;
        c.csize = chunk.size;
        c.location = api::ChunkLocation::root_file;
        c.offset = chunk.offset;
        c.path = common::path_of(q->column_text(0)) / common::path_of(q->column_text(1));
        c.file_size = static_cast<std::uint64_t>(q->column_int(2));
        c.file_mtime_ns = q->column_int(3);
        c.file_object = q->column_int(4);
        return c;
    }();
    return found.transform_error(from_db);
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

ContentResult<ChunkFile> ContentStore::open_chunk(const StoredChunk& chunk) {
    if (chunk.location == api::ChunkLocation::sfc_slice) {
        // Dzierżawa wycinka i chunków jego kontenera (GC nie usunie ich w trakcie wysyłki).
        ChunkLease held = lease_stored(chunk);
        auto data = read_chunk_data(chunk);
        if (!data) {
            return std::unexpected(data.error());
        }
        return ChunkFile{std::make_unique<std::istringstream>(std::string(data->begin(), data->end())),
                         chunk.size, std::move(held)};
    }
    if (chunk.location == api::ChunkLocation::root_file) {
        ChunkLease lease = leases_.acquire(chunk.sha256);
        std::ifstream in(chunk.path, std::ios::binary | std::ios::ate);
        const auto size = in ? static_cast<std::uint64_t>(static_cast<std::streamoff>(in.tellg())) : 0;
        bool ok = in && size == chunk.file_size && file_mtime_ns(chunk.path) == chunk.file_mtime_ns &&
                  chunk.size <= manifest::kMaxChunkSize && chunk.offset <= size &&
                  chunk.size <= size - chunk.offset;
        std::string data;
        if (ok) {
            data.resize(chunk.size);
            in.seekg(static_cast<std::streamoff>(chunk.offset));
            in.read(data.data(), static_cast<std::streamsize>(data.size()));
            ok = in.good() && crypto::sha256(std::string_view(data)) == chunk.sha256;
        }
        if (!ok) {
            return fail(ContentErrc::invalid, "plik w korzeniu zmieniony poza serwerem");
        }
        return ChunkFile{std::make_unique<std::istringstream>(std::move(data)), chunk.size, std::move(lease)};
    }
    auto file = std::make_unique<std::ifstream>();
    ChunkFile out{nullptr, chunk.csize, leases_.acquire(chunk.sha256)};
    if ((chunk.location != api::ChunkLocation::store && chunk.location != api::ChunkLocation::gog_chunk) ||
        chunk.path.empty() || chunk.csize > manifest::max_zlib_csize(manifest::kMaxChunkSize)) {
        return fail(ContentErrc::missing, "chunk poza magazynem serwera");
    }
    file->open(chunk.path, std::ios::binary | std::ios::ate);
    if (!*file || static_cast<std::uint64_t>(static_cast<std::streamoff>(file->tellg())) != chunk.csize) {
        return fail(ContentErrc::io_error, "brak albo zły rozmiar pliku chunka");
    }
    file->seekg(0);
    out.in = std::move(file);
    return out;
}

std::filesystem::path ContentStore::gog_chunk_rel(const crypto::Md5Digest& md5c) {
    return md5_rel(md5c);
}

ContentResult<GogChunk> ContentStore::verify_gog_chunk(std::span<const std::uint8_t> stored,
                                                       const crypto::Md5Digest& md5c, std::uint64_t size,
                                                       const std::optional<crypto::Md5Digest>& md5) {
    // Limit kontenera SFC: rozmiar chunka pliku (32 MiB) pilnuje już parser manifestu.
    if (size == 0 || size > kMaxSfcBytes || stored.size() > manifest::max_zlib_csize(size)) {
        return fail(ContentErrc::invalid, "rozmiar chunka GOG poza limitem");
    }
    if (crypto::md5(stored) != md5c) {
        return fail(ContentErrc::invalid, "MD5 skompresowanego chunka GOG niezgodny z nazwą");
    }
    auto data = manifest::inflate_chunk(stored, size, kMaxSfcBytes);  // dokładnie `size` bajtów (R5-03)
    if (!data) {
        return fail(data.error());
    }
    if (md5 && crypto::md5(*data) != *md5) {
        return fail(ContentErrc::invalid, "MD5 chunka GOG po dekompresji niezgodny");
    }
    return GogChunk{md5c, stored.size(), size, crypto::sha256(*data)};
}

ContentResult<void> ContentStore::write_gog_chunk(const crypto::Md5Digest& md5c,
                                                  std::span<const std::uint8_t> stored) const {
    // 5d-21 (decyzja użytkownika 2026-12-22): chunk bez wymuszonego zapisu na nośnik — przy grach z tysiącami
    // drobnych chunków `FlushFileBuffers` każdego (30–60 ms na macierzy HDD) ograniczał pobieranie do kilku
    // MB/s. Treść jest sprawdzalna: nazwa = MD5, zlib ma sumę Adler-32, odczyt i weryfikacja magazynu liczą
    // SHA-256 — chunk uszkodzony przy zaniku zasilania wychodzi jako błąd i jest pobierany ponownie.
    return write_gog(md5_rel(md5c), stored, false);
}

ContentResult<void> ContentStore::write_gog_file(const std::filesystem::path& rel,
                                                 std::span<const std::uint8_t> stored) const {
    return write_gog(rel, stored, true);
}

ContentResult<void> ContentStore::write_gog(const std::filesystem::path& rel,
                                            std::span<const std::uint8_t> stored, bool flushed) const {
    if (!gog_root_) {
        return fail(ContentErrc::missing, "brak magazynu GOG");
    }
    if (rel.empty() || rel.has_root_path() ||
        std::ranges::any_of(rel, [](const auto& seg) { return seg == ".."; })) {
        return fail(ContentErrc::invalid, "ścieżka spoza magazynu GOG");
    }
    const std::filesystem::path path = *gog_root_ / rel;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (storage::write_file_atomic(path, stored, {},
                                   flushed ? storage::Durability::flushed : storage::Durability::cached) !=
        storage::AtomicWrite::ok) {
        return fail(ContentErrc::io_error, "zapis chunka GOG nie powiódł się");
    }
    return {};
}

ContentResult<void> ContentStore::record_gog_chunk(const GogChunk& c, std::int64_t verified_at) {
    return record_gog_chunks({&c, 1}, verified_at);
}

ContentResult<void> ContentStore::record_gog_chunks(std::span<const GogChunk> chunks,
                                                    std::int64_t verified_at) {
    if (chunks.empty()) {
        return {};
    }
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(from_db(tx.error()));
    }
    const auto put = [&]() -> DbResult<void> {
        auto ch = db_->prepare(
            "INSERT INTO chunks(sha256, size, csize, comp, loc_kind, verified_at) "
            "VALUES(?1, ?2, ?3, 'zlib', 'gog_chunk', ?4) "
            "ON CONFLICT(sha256) DO NOTHING");
        ES_TRY(ch);
        auto m = db_->prepare(
            "INSERT INTO chunk_md5c(md5c, csize, size, sha256) VALUES(?1, ?2, ?3, ?4) "
            "ON CONFLICT(md5c, csize, size) DO NOTHING");
        ES_TRY(m);
        for (const GogChunk& c : chunks) {
            ES_TRY(ch->reset());
            ES_TRY(ch->bind_blob(1, bytes_of(c.sha256)));
            ES_TRY(ch->bind_int(2, static_cast<std::int64_t>(c.size)));
            ES_TRY(ch->bind_int(3, static_cast<std::int64_t>(c.csize)));
            ES_TRY(ch->bind_int(4, verified_at));
            ES_TRY(run(ch));
            ES_TRY(m->reset());
            ES_TRY(m->bind_blob(1, bytes_of(c.md5c)));
            ES_TRY(m->bind_int(2, static_cast<std::int64_t>(c.csize)));
            ES_TRY(m->bind_int(3, static_cast<std::int64_t>(c.size)));
            ES_TRY(m->bind_blob(4, bytes_of(c.sha256)));
            ES_TRY(run(m));
        }
        return {};
    };
    ES_TRY(put().transform_error(from_db));
    return tx->commit().transform_error(from_db);
}

ContentResult<void> ContentStore::mark_root_file_changed(Id file_object) {
    auto mark = db_->prepare("UPDATE file_objects SET state = 'changed' WHERE id = ?1 AND state = 'ok'");
    const auto marked = [&]() -> DbResult<void> {
        ES_TRY(mark);
        ES_TRY(mark->bind_int(1, file_object));
        return run(mark);
    }();
    return marked.transform_error(from_db);
}

std::optional<std::int64_t> ContentStore::file_mtime_ns(const std::filesystem::path& file) {
    // Win32 zamiast `std::filesystem::last_write_time` (fałszywy alarm analizatora clang-tidy o enumie).
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &d) == 0) {
        return std::nullopt;
    }
    const auto ticks =
        static_cast<std::int64_t>((static_cast<std::uint64_t>(d.ftLastWriteTime.dwHighDateTime) << 32U) |
                                  d.ftLastWriteTime.dwLowDateTime);
    return ticks * 100;  // jednostki 100 ns
}

ContentResult<Id> ContentStore::record_root_file(const RootFile& f, UnixMs now) {
    std::uint64_t covered = 0;
    for (std::size_t i = 0; i < f.chunks.size(); ++i) {
        covered += std::min(kRootChunk, f.size - std::min(f.size, i * kRootChunk));
    }
    if (covered != f.size || f.chunks.size() != (f.size + kRootChunk - 1) / kRootChunk || f.rel.empty()) {
        return fail(ContentErrc::invalid, "chunki pliku w korzeniu nie pokrywają pliku");
    }
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(from_db(tx.error()));
    }
    const std::string root = common::utf8_of(f.root);
    const auto put = [&]() -> DbResult<Id> {
        auto r = db_->prepare("SELECT id, path FROM library_roots WHERE kind = 'gog'");
        ES_TRY(r);
        auto row = first_row(r);
        ES_TRY(row);
        Id root_id = 0;
        if (*row) {
            if (r->column_text(1) != root) {
                return std::unexpected(
                    DbError{DbErrc::constraint, 0, "korzeń gog w bazie wskazuje inny katalog"});
            }
            root_id = r->column_int(0);
        } else {
            auto ins =
                db_->prepare("INSERT INTO library_roots(kind, path, created_at) VALUES('gog', ?1, ?2)");
            ES_TRY(ins);
            ES_TRY(ins->bind_text(1, root));
            ES_TRY(ins->bind_int(2, now));
            ES_TRY(run(ins));
            root_id = db_->last_insert_rowid();
        }
        auto old = db_->prepare("SELECT object_id FROM root_file_paths WHERE root_id = ?1 AND rel_path = ?2");
        ES_TRY(old);
        ES_TRY(old->bind_int(1, root_id));
        ES_TRY(old->bind_text(2, f.rel));
        auto had = first_row(old);
        ES_TRY(had);
        if (*had) {
            const Id prev = old->column_int(0);
            auto drop = db_->prepare("DELETE FROM chunks WHERE loc_kind = 'root_file' AND loc_file_id = ?1");
            ES_TRY(drop);
            ES_TRY(drop->bind_int(1, prev));
            ES_TRY(run(drop));
            auto gone = db_->prepare("UPDATE file_objects SET state = 'missing' WHERE id = ?1");
            ES_TRY(gone);
            ES_TRY(gone->bind_int(1, prev));
            ES_TRY(run(gone));
        }
        auto obj = db_->prepare(
            "INSERT INTO file_objects(size, mtime_ns, sha256, state, indexed_at) VALUES(?1, ?2, ?3, 'ok', "
            "?4)");
        ES_TRY(obj);
        ES_TRY(obj->bind_int(1, static_cast<std::int64_t>(f.size)));
        ES_TRY(obj->bind_int(2, f.mtime_ns));
        ES_TRY(obj->bind_blob(3, bytes_of(f.sha256)));
        ES_TRY(obj->bind_int(4, now));
        ES_TRY(run(obj));
        const Id id = db_->last_insert_rowid();
        auto path = db_->prepare(
            "INSERT INTO root_file_paths(root_id, rel_path, object_id, seen_at) VALUES(?1, ?2, ?3, ?4) "
            "ON CONFLICT(root_id, rel_path) DO UPDATE SET object_id = excluded.object_id, seen_at = "
            "excluded.seen_at");
        ES_TRY(path);
        ES_TRY(path->bind_int(1, root_id));
        ES_TRY(path->bind_text(2, f.rel));
        ES_TRY(path->bind_int(3, id));
        ES_TRY(path->bind_int(4, now));
        ES_TRY(run(path));
        auto ch = db_->prepare(
            "INSERT INTO chunks(sha256, size, csize, comp, loc_kind, loc_file_id, loc_offset) "
            "VALUES(?1, ?2, ?2, 'none', 'root_file', ?3, ?4) ON CONFLICT(sha256) DO NOTHING");
        ES_TRY(ch);
        for (std::size_t i = 0; i < f.chunks.size(); ++i) {
            const std::uint64_t at = i * kRootChunk;
            ES_TRY(ch->reset());
            ES_TRY(ch->bind_blob(1, bytes_of(f.chunks[i])));
            ES_TRY(ch->bind_int(2, static_cast<std::int64_t>(std::min(kRootChunk, f.size - at))));
            ES_TRY(ch->bind_int(3, id));
            ES_TRY(ch->bind_int(4, static_cast<std::int64_t>(at)));
            ES_TRY(run(ch));
        }
        return id;
    };
    auto id = put();
    if (!id) {
        return std::unexpected(from_db(id.error()));
    }
    ES_TRY(tx->commit().transform_error(from_db));
    return *id;
}

ContentResult<std::optional<Digest>> ContentStore::find_gog_chunk(const crypto::Md5Digest& md5c,
                                                                  std::uint64_t csize, std::uint64_t size) {
    auto s = db_->prepare(
        "SELECT m.sha256 FROM chunk_md5c m JOIN chunks c ON c.sha256 = m.sha256 "
        "WHERE m.md5c = ?1 AND m.csize = ?2 AND m.size = ?3");
    const auto found = [&]() -> DbResult<std::optional<Digest>> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(md5c)));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(csize)));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(size)));
        auto row = first_row(s);
        ES_TRY(row);
        return *row ? std::optional(digest_of(s->column_blob(0))) : std::nullopt;
    }();
    return found.transform_error(from_db);
}

ContentResult<std::vector<std::uint8_t>> ContentStore::read_chunk_data(const StoredChunk& chunk) const {
    if (chunk.location == api::ChunkLocation::sfc_slice) {
        auto container = sfc_container(chunk);
        if (!container) {
            return std::unexpected(container.error());
        }
        const auto& c = **container;
        if (chunk.size == 0 || chunk.offset > c.size() || chunk.size > c.size() - chunk.offset) {
            return fail(ContentErrc::invalid, "wycinek poza kontenerem SFC");
        }
        const auto first = c.begin() + static_cast<std::ptrdiff_t>(chunk.offset);
        std::vector<std::uint8_t> out(first, first + static_cast<std::ptrdiff_t>(chunk.size));
        if (crypto::sha256(out) != chunk.sha256) {
            return fail(ContentErrc::invalid, "SHA-256 wycinka SFC niezgodny");
        }
        return out;
    }
    // Chunk GOG (także część kontenera SFC) do `kMaxSfcBytes`; reszta magazynu do 32 MiB.
    const std::uint64_t limit =
        chunk.location == api::ChunkLocation::gog_chunk ? kMaxSfcBytes : manifest::kMaxChunkSize;
    if (chunk.path.empty() || chunk.csize > manifest::max_zlib_csize(limit)) {
        return fail(ContentErrc::missing, "chunk bez pliku");
    }
    const auto bytes = read_file(chunk.path, chunk.csize);
    if (!bytes || bytes->size() != chunk.csize) {
        return fail(ContentErrc::io_error, "brak albo zły rozmiar pliku chunka");
    }
    auto data = manifest::verify_chunk(manifest::Chunk{chunk.sha256, 0, chunk.size, chunk.csize, chunk.comp},
                                       as_u8(*bytes), limit);
    if (!data) {
        return fail(data.error());
    }
    return std::move(*data);
}

ContentResult<std::vector<std::uint8_t>> ContentStore::read_chunk_data_trusted(
    const StoredChunk& chunk) const {
    if (chunk.location != api::ChunkLocation::gog_chunk || chunk.comp != api::ChunkCompression::zlib ||
        chunk.path.empty() || chunk.csize > manifest::max_zlib_csize(kMaxSfcBytes)) {
        return read_chunk_data(chunk);  // inne miejsca: pełne sprawdzenie jak dotąd
    }
    const auto bytes = read_file(chunk.path, chunk.csize);
    if (!bytes || bytes->size() != chunk.csize) {
        return fail(ContentErrc::io_error, "brak albo zły rozmiar pliku chunka");
    }
    auto data = manifest::inflate_chunk(as_u8(*bytes), chunk.size, kMaxSfcBytes);  // dokładnie `size` bajtów
    if (!data) {
        return fail(data.error());
    }
    return std::move(*data);
}

ContentResult<std::shared_ptr<const std::vector<std::uint8_t>>> ContentStore::sfc_container(
    const StoredChunk& slice) const {
    if (auto hit = sfc_cache_.get(slice.sfc)) {
        return hit;
    }
    if (slice.sfc_size > kMaxSfcBytes || slice.sfc_parts.empty()) {
        return fail(ContentErrc::invalid, "kontener SFC poza limitem");
    }
    auto data = std::make_shared<std::vector<std::uint8_t>>();
    data->reserve(static_cast<std::size_t>(slice.sfc_size));
    for (const StoredChunk& p : slice.sfc_parts) {
        auto part = read_chunk_data(p);
        if (!part) {
            return std::unexpected(part.error());
        }
        if (data->size() + part->size() > slice.sfc_size) {
            return fail(ContentErrc::invalid, "kontener SFC większy niż zapisany");
        }
        data->insert(data->end(), part->begin(), part->end());
    }
    if (data->size() != slice.sfc_size || crypto::sha256(*data) != slice.sfc) {
        return fail(ContentErrc::invalid, "SHA-256 kontenera SFC niezgodny");
    }
    std::shared_ptr<const std::vector<std::uint8_t>> out = std::move(data);
    sfc_cache_.put(slice.sfc, out);
    return out;
}

ContentResult<void> ContentStore::record_sfc(const Digest& container, std::uint64_t size,
                                             std::span<const Digest> parts,
                                             std::span<const SfcSlice> slices) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(from_db(tx.error()));
    }
    const auto put = [&]() -> DbResult<void> {
        auto c = db_->prepare(
            "INSERT INTO sfc_containers(sha256, size, chunks) VALUES(?1, ?2, ?3) ON CONFLICT(sha256) DO "
            "NOTHING");
        ES_TRY(c);
        ES_TRY(c->bind_blob(1, bytes_of(container)));
        ES_TRY(c->bind_int(2, static_cast<std::int64_t>(size)));
        ES_TRY(c->bind_blob(3, std::as_bytes(parts)));
        ES_TRY(run(c));
        for (const SfcSlice& sl : slices) {
            auto s = db_->prepare(
                "INSERT INTO chunks(sha256, size, csize, comp, loc_kind, loc_sfc, loc_offset) "
                "VALUES(?1, ?2, ?2, 'none', 'sfc_slice', ?3, ?4) ON CONFLICT(sha256) DO NOTHING");
            ES_TRY(s);
            ES_TRY(s->bind_blob(1, bytes_of(sl.sha256)));
            ES_TRY(s->bind_int(2, static_cast<std::int64_t>(sl.size)));
            ES_TRY(s->bind_blob(3, bytes_of(container)));
            ES_TRY(s->bind_int(4, static_cast<std::int64_t>(sl.offset)));
            ES_TRY(run(s));
        }
        return {};
    };
    ES_TRY(put().transform_error(from_db));
    return tx->commit().transform_error(from_db);
}

std::shared_ptr<const std::vector<std::uint8_t>> SfcCache::get(const Digest& id) {
    const std::scoped_lock lock(mutex_);
    const auto it = index_.find(id);
    if (it == index_.end()) {
        return nullptr;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->second;
}

void SfcCache::put(const Digest& id, std::shared_ptr<const std::vector<std::uint8_t>> data) {
    const std::scoped_lock lock(mutex_);
    if (data == nullptr || data->size() > limit_ || index_.contains(id)) {
        return;
    }
    bytes_ += data->size();
    lru_.emplace_front(id, std::move(data));
    index_[id] = lru_.begin();
    while (bytes_ > limit_) {
        bytes_ -= lru_.back().second->size();
        index_.erase(lru_.back().first);
        lru_.pop_back();
    }
}

std::size_t SfcCache::bytes() const {
    const std::scoped_lock lock(mutex_);
    return bytes_;
}

ContentResult<api::UpdateCheckResponse> ContentStore::check_updates(
    const std::vector<api::PackageVersionRef>& items) {
    // Całe żądanie jednym zapytaniem: lista id jako tablica JSON (`json_each`), wiersz na pozycję w
    // kolejności żądania; brak wersji `current` → NULL (R3-19: 1000 pozycji × 8 klientów pod jednym
    // `db_mutex`).
    boost::json::array ids;
    ids.reserve(items.size());
    for (const api::PackageVersionRef& item : items) {
        ids.emplace_back(item.package);
    }
    auto s = db_->prepare(
        "SELECT j.key, v.index_sha256 FROM json_each(?1) j "
        "LEFT JOIN packages p ON p.id = j.value "
        "LEFT JOIN package_versions v ON v.id = p.current_version_id AND v.state = 'current' "
        "ORDER BY j.key");
    const auto checked = [&]() -> DbResult<api::UpdateCheckResponse> {
        ES_TRY(s);
        ES_TRY(s->bind_text(1, boost::json::serialize(ids)));
        api::UpdateCheckResponse out;
        for (;;) {
            auto row = first_row(s);
            ES_TRY(row);
            if (!*row) {
                return out;
            }
            const auto index = static_cast<std::size_t>(s->column_int(0));
            if (index >= items.size()) {
                continue;
            }
            const api::PackageVersionRef& item = items[index];
            if (s->column_is_null(1)) {
                out.gone.push_back(item.package);
            } else if (const std::string hex = hex_of(digest_of(s->column_blob(1)));
                       hex != item.index_sha256) {
                out.changed.push_back(api::PackageVersionRef{item.package, hex});
            }
        }
    }();
    return checked.transform_error(from_db);
}

ContentResult<void> ContentStore::retire_package(std::string_view package_id, UnixMs now, UnixMs grace_ms) {
    const auto apply = [&]() -> DbResult<void> {
        auto tx = db_->begin();
        ES_TRY(tx);
        auto retire = db_->prepare(
            "UPDATE package_versions SET state = 'retiring', retire_after = ?2 "
            "WHERE package_id = ?1 AND state = 'current'");
        ES_TRY(retire);
        ES_TRY(retire->bind_text(1, package_id));
        ES_TRY(retire->bind_int(2, now + grace_ms));
        ES_TRY(run(retire));
        auto pkg = db_->prepare("UPDATE packages SET current_version_id = NULL WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        ES_TRY(run(pkg));
        ES_TRY(touch_package(*db_, package_id));
        return tx->commit();
    };
    return apply().transform_error(from_db);
}

ContentResult<void> ContentStore::revoke_now(Id version_id, UnixMs now, const std::function<bool()>& also) {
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
        const auto restored = previous_of(*db_, package_id);
        ES_TRY(restored);
        if (*restored) {
            auto promote = db_->prepare(
                "UPDATE package_versions SET state = 'current', retire_after = NULL WHERE id = ?1");
            ES_TRY(promote);
            ES_TRY(promote->bind_int(1, (*restored)->id));
            ES_TRY(run(promote));
        }
        auto pkg = db_->prepare("UPDATE packages SET current_version_id = ?2 WHERE id = ?1");
        ES_TRY(pkg);
        ES_TRY(pkg->bind_text(1, package_id));
        ES_TRY(*restored ? pkg->bind_int(2, (*restored)->id) : pkg->bind_null(2));
        ES_TRY(run(pkg));
        ES_TRY(touch_package(*db_, package_id));
        return true;
    }();
    if (!apply) {
        return std::unexpected(from_db(apply.error()));
    }
    if (!*apply) {
        return fail(ContentErrc::invalid, "brak wersji");
    }
    if (also && !also()) {
        return fail(ContentErrc::io_error, "wycofanie wersji: zapis powiązanych danych");
    }
    return tx->commit().transform_error(from_db);
}

// ------------------------------------------------------------------------------------------------------ GC

namespace {

constexpr std::uint8_t kGcChunk = 0;
constexpr std::uint8_t kGcManifest = 1;
constexpr std::uint8_t kGcGogChunk = 2;  // chunk `gog_chunk`: wiersze i plik(i) w `<gog_root>`
constexpr std::uint8_t kGcSfcSlice = 3;  // wycinek SFC: tylko wiersz (treść jest w kontenerze)
constexpr std::size_t kGcRecord = 1 + sizeof(Digest);
constexpr std::uintmax_t kMaxGcListBytes = std::uintmax_t{2} * manifest::kMaxChunks * kGcRecord;

std::filesystem::path gc_list_rel(Id run_id) {
    return std::filesystem::path("gc") / (std::to_string(run_id) + ".bin");
}

// Każdy wiersz zapytania bez parametrów poza `?1 = bind`: `each(statement)`.
template <class Each>
DbResult<void> for_rows(Database& db, Sql sql, std::optional<std::int64_t> bind, Each&& each) {
    auto s = db.prepare(sql);
    ES_TRY(s);
    if (bind) {
        ES_TRY(s->bind_int(1, *bind));
    }
    for (;;) {
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return {};
        }
        each(*s);
    }
}

}  // namespace

ContentResult<bool> ContentStore::gc_held() {
    return db_->query_text("SELECT value FROM settings WHERE key = 'gc.held'")
        .transform([](const auto& v) { return v.has_value(); })
        .transform_error(from_db);
}

ContentResult<void> ContentStore::gc_allow() {
    return db_->execute("DELETE FROM settings WHERE key = 'gc.held'").transform_error(from_db);
}

ContentResult<api::AdminUnused> ContentStore::gc_preview(UnixMs now) {
    constexpr std::size_t kListed = 2000;
    api::AdminUnused out;
    auto held = gc_held();
    ES_TRY(held);
    out.held = *held;
    const auto rows = [&]() -> DbResult<void> {
        auto s = db_->prepare(
            "SELECT COALESCE(NULLIF(p.title, ''), p.id), p.kind, COALESCE(v.label, ''), "
            "COALESCE((SELECT SUM(m.size) FROM version_units u JOIN manifests m ON m.sha256 = "
            "u.manifest_sha256 "
            "WHERE u.version_id = v.id), 0) AS bytes, p.current_version_id IS NOT NULL "
            "FROM package_versions v JOIN packages p ON p.id = v.package_id "
            "WHERE v.state = 'retiring' AND v.retire_after <= ?1 ORDER BY bytes DESC, v.id");
        ES_TRY(s);
        ES_TRY(s->bind_int(1, now));
        for (;;) {
            auto row = first_row(s);
            ES_TRY(row);
            if (!*row) {
                return {};
            }
            ++out.count;
            out.bytes += s->column_int(3);
            const auto kind = api::parse<api::PackageKind>(s->column_text(1));
            if (kind && out.items.size() < kListed) {
                out.items.push_back(
                    {s->column_text(0), *kind, s->column_text(2), s->column_int(3), s->column_int(4) != 0});
            }
        }
    }();
    ES_TRY(rows.transform_error(from_db));
    return out;
}

ContentResult<GcRun> ContentStore::gc_freeze(UnixMs now, const std::function<void()>& pause) {
    constexpr std::size_t kPauseEvery = 50;
    auto expire = db_->prepare(
        "UPDATE package_versions SET state = 'retired' WHERE state = 'retiring' AND retire_after <= ?1");
    const auto step1 = [&]() -> DbResult<void> {
        ES_TRY(expire);
        ES_TRY(expire->bind_int(1, now));
        ES_TRY(run(expire));
        // Kawałki nieudanego pobierania znikają, więc „Ponów” zaczyna je od nowa.
        return db_->execute(
            "DELETE FROM job_checkpoints WHERE job_id IN (SELECT id FROM jobs WHERE kind = 'gog_ingest' AND "
            "state = 'failed')");
    };
    ES_TRY(step1().transform_error(from_db));

    std::vector<Id> live_versions;
    GcRun out;
    ES_TRY(for_rows(*db_, "SELECT id, state FROM package_versions", std::nullopt, [&](const Statement& st) {
               const Id id = st.column_int(0);
               out.max_version_id = std::max(out.max_version_id, id);
               if (st.column_text(1) != "retired") {
                   live_versions.push_back(id);
               }
           }).transform_error(from_db));
    // Brak lub uszkodzenie ChunkSetu żywej wersji przerywa GC: lepiej nic nie usunąć niż usunąć żywe chunki.
    std::vector<Digest> live;
    for (std::size_t n = 0; n < live_versions.size(); ++n) {
        if (pause && n % kPauseEvery == kPauseEvery - 1) {
            pause();
        }
        auto set = chunk_set(live_versions[n]);
        ES_TRY(set);
        live.insert(live.end(), set->keys().begin(), set->keys().end());
    }
    std::ranges::sort(live);
    ES_TRY(add_sfc_parts(live).transform_error(from_db));

    std::vector<std::uint8_t> list;
    const auto add = [&list](std::uint8_t kind, const Digest& d) {
        list.push_back(kind);
        list.insert(list.end(), d.begin(), d.end());
    };
    ES_TRY(for_rows(*db_, "SELECT sha256 FROM chunks WHERE loc_kind = 'store'", std::nullopt,
                    [&](const Statement& st) {
                        const Digest d = digest_of(st.column_blob(0));
                        if (!std::ranges::binary_search(live, d)) {
                            add(kGcChunk, d);
                        }
                    })
               .transform_error(from_db));
    ES_TRY(for_rows(*db_, "SELECT sha256 FROM chunks WHERE loc_kind = 'sfc_slice'", std::nullopt,
                    [&](const Statement& st) {
                        const Digest d = digest_of(st.column_blob(0));
                        if (!std::ranges::binary_search(live, d)) {
                            add(kGcSfcSlice, d);
                        }
                    })
               .transform_error(from_db));
    if (gog_root_) {
        ES_TRY(for_rows(*db_, "SELECT sha256 FROM chunks WHERE loc_kind = 'gog_chunk'", std::nullopt,
                        [&](const Statement& st) {
                            const Digest d = digest_of(st.column_blob(0));
                            if (!std::ranges::binary_search(live, d)) {
                                add(kGcGogChunk, d);
                            }
                        })
                   .transform_error(from_db));
    }
    ES_TRY(for_rows(*db_,
                    "SELECT m.sha256 FROM manifests m WHERE NOT EXISTS (SELECT 1 FROM version_units u "
                    "JOIN package_versions v ON v.id = u.version_id WHERE u.manifest_sha256 = m.sha256 "
                    "AND v.state IN ('current', 'staging', 'retiring'))",
                    std::nullopt,
                    [&](const Statement& st) { add(kGcManifest, digest_of(st.column_blob(0))); })
               .transform_error(from_db));

    auto ins = db_->prepare("INSERT INTO gc_runs(started_at, phase) VALUES(?1, 'frozen')");
    const auto start = [&]() -> DbResult<void> {
        ES_TRY(ins);
        ES_TRY(ins->bind_int(1, now));
        return run(ins);
    };
    ES_TRY(start().transform_error(from_db));
    out.run_id = db_->last_insert_rowid();
    out.total = list.size() / kGcRecord;
    const std::filesystem::path rel = gc_list_rel(out.run_id);
    std::error_code ec;
    std::filesystem::create_directories((dir_ / rel).parent_path(), ec);
    if (storage::write_file_atomic(dir_ / rel, list) != storage::AtomicWrite::ok) {
        return fail(ContentErrc::io_error, "zapis listy GC nie powiódł się");
    }
    auto upd = db_->prepare("UPDATE gc_runs SET frozen_list_path = ?2 WHERE id = ?1");
    const auto set_path = [&]() -> DbResult<void> {
        ES_TRY(upd);
        ES_TRY(upd->bind_int(1, out.run_id));
        ES_TRY(upd->bind_text(2, rel.generic_string()));
        return run(upd);
    };
    ES_TRY(set_path().transform_error(from_db));
    return out;
}

ContentResult<std::optional<GcRun>> ContentStore::gc_delete(const GcRun& run_state, std::size_t batch) {
    const auto list = read_file(dir_ / gc_list_rel(run_state.run_id), kMaxGcListBytes);
    if (!list || list->size() % kGcRecord != 0) {
        return fail(ContentErrc::io_error, "brak albo uszkodzona lista GC");
    }
    // Treść wersji dodanych albo przywróconych (`stage_version`) po zamrożeniu jest chroniona: tylko one mogą
    // dodać odwołanie do wpisu listy.
    std::vector<Digest> protected_chunks;
    std::vector<Id> newer;
    ES_TRY(for_rows(*db_,
                    "SELECT id FROM package_versions WHERE state <> 'retired' AND (id > ?1 OR created_at >= "
                    "(SELECT MAX(started_at) FROM gc_runs))",
                    run_state.max_version_id,
                    [&](const Statement& st) { newer.emplace_back(st.column_int(0)); })
               .transform_error(from_db));
    for (const Id id : newer) {
        auto set = chunk_set(id);
        ES_TRY(set);
        protected_chunks.insert(protected_chunks.end(), set->keys().begin(), set->keys().end());
    }
    std::ranges::sort(protected_chunks);
    ES_TRY(add_sfc_parts(protected_chunks).transform_error(from_db));
    std::vector<Digest> protected_manifests;
    ES_TRY(for_rows(
               *db_,
               "SELECT u.manifest_sha256 FROM version_units u JOIN package_versions v ON v.id = u.version_id "
               "WHERE v.state <> 'retired' AND (v.id > ?1 OR v.created_at >= (SELECT MAX(started_at) FROM "
               "gc_runs))",
               run_state.max_version_id,
               [&](const Statement& st) { protected_manifests.emplace_back(digest_of(st.column_blob(0))); })
               .transform_error(from_db));
    std::ranges::sort(protected_manifests);

    const std::uint64_t count = list->size() / kGcRecord;
    const std::uint64_t end = std::min<std::uint64_t>(count, run_state.position + batch);
    for (std::uint64_t i = run_state.position; i < end; ++i) {
        const auto* rec = reinterpret_cast<const std::uint8_t*>(list->data()) + (i * kGcRecord);  // NOLINT
        Digest sha{};
        std::memcpy(sha.data(), rec + 1, sha.size());  // NOLINT(*-pointer-arithmetic)
        const std::uint8_t kind = rec[0];              // NOLINT(*-pointer-arithmetic)
        const bool is_chunk = kind != kGcManifest;
        if (std::ranges::binary_search(is_chunk ? protected_chunks : protected_manifests, sha)) {
            continue;
        }
        DbResult<void> removed;
        if (kind == kGcSfcSlice) {
            const auto remove_slice = [&] {
                auto del = db_->prepare("DELETE FROM chunks WHERE sha256 = ?1 AND loc_kind = 'sfc_slice'");
                removed = [&]() -> DbResult<void> {
                    ES_TRY(del);
                    ES_TRY(del->bind_blob(1, bytes_of(sha)));
                    return run(del);
                }();
            };
            (void)leases_.remove_if_unleased(sha, remove_slice);
            ES_TRY(removed.transform_error(from_db));
            continue;
        }
        if (kind == kGcGogChunk) {
            if (!gog_root_) {
                continue;  // magazyn GOG zniknął z konfiguracji: nic nie usuwamy
            }
            const auto remove_gog = [&] { removed = remove_gog_chunk(sha); };
            (void)leases_.remove_if_unleased(sha, remove_gog);
            ES_TRY(removed.transform_error(from_db));
            continue;
        }
        const auto remove = [&] {
            auto del =
                db_->prepare(is_chunk ? Sql{"DELETE FROM chunks WHERE sha256 = ?1 AND loc_kind = 'store'"}
                                      : Sql{"DELETE FROM manifests WHERE sha256 = ?1"});
            removed = [&]() -> DbResult<void> {
                ES_TRY(del);
                ES_TRY(del->bind_blob(1, bytes_of(sha)));
                return run(del);
            }();
            if (removed) {  // najpierw wiersz, potem plik: nigdy wiersz bez pliku
                std::error_code ec;
                std::filesystem::remove(dir_ / (is_chunk ? chunk_rel(sha) : document_rel("manifests", sha)),
                                        ec);
            }
        };
        if (is_chunk) {
            (void)leases_.remove_if_unleased(sha, remove);  // czytany chunk zostaje do następnego przebiegu
        } else {
            remove();
        }
        ES_TRY(removed.transform_error(from_db));
    }
    if (end == count) {
        return std::nullopt;
    }
    return GcRun{run_state.run_id, run_state.max_version_id, end, count};
}

DbResult<void> ContentStore::add_sfc_parts(std::vector<Digest>& sorted) {
    if (sorted.empty()) {
        return {};
    }
    std::vector<Digest> extra;
    ES_TRY(for_rows(*db_,
                    "SELECT c.sha256, s.chunks FROM chunks c JOIN sfc_containers s ON s.sha256 = c.loc_sfc "
                    "WHERE c.loc_kind = 'sfc_slice'",
                    std::nullopt, [&](const Statement& st) {
                        if (!std::ranges::binary_search(sorted, digest_of(st.column_blob(0)))) {
                            return;
                        }
                        const std::vector<std::byte> blob = st.column_blob(1);
                        const std::size_t first = extra.size();
                        extra.resize(first + (blob.size() / sizeof(Digest)));
                        std::memcpy(extra.data() + first, blob.data(),
                                    (extra.size() - first) * sizeof(Digest));
                    }));
    sorted.insert(sorted.end(), extra.begin(), extra.end());
    std::ranges::sort(sorted);
    const auto dup = std::ranges::unique(sorted);
    sorted.erase(dup.begin(), dup.end());
    return {};
}

DbResult<void> ContentStore::remove_gog_chunk(const Digest& sha) {
    std::vector<crypto::Md5Digest> names;
    auto q = db_->prepare("SELECT md5c FROM chunk_md5c WHERE sha256 = ?1");
    ES_TRY(q);
    ES_TRY(q->bind_blob(1, bytes_of(sha)));
    for (;;) {
        auto row = q->step();
        ES_TRY(row);
        if (!*row) {
            break;
        }
        names.push_back(md5_of(q->column_blob(0)));
    }
    auto tx = db_->begin();
    ES_TRY(tx);
    auto c = db_->prepare("DELETE FROM chunks WHERE sha256 = ?1 AND loc_kind = 'gog_chunk'");
    ES_TRY(c);
    ES_TRY(c->bind_blob(1, bytes_of(sha)));
    ES_TRY(run(c));
    auto m = db_->prepare("DELETE FROM chunk_md5c WHERE sha256 = ?1");
    ES_TRY(m);
    ES_TRY(m->bind_blob(1, bytes_of(sha)));
    ES_TRY(run(m));
    ES_TRY(tx->commit());
    for (const auto& n : names) {  // najpierw wiersze, potem pliki: nigdy wiersz bez pliku
        std::error_code ec;
        std::filesystem::remove(*gog_root_ / md5_rel(n), ec);
    }
    return {};
}

std::vector<Digest> ContentStore::old_chunk_files() const {
    std::vector<Digest> out;
    std::error_code ec;
    const std::filesystem::path chunks_dir = dir_ / "chunks";
    if (!std::filesystem::is_directory(chunks_dir, ec)) {
        return out;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(chunks_dir, ec)) {
        if (!entry.is_regular_file(ec) || !older_than_hour(entry.path())) {
            continue;
        }
        if (const auto sha = crypto::sha256_from_hex(common::utf8_of(entry.path().filename()))) {
            out.push_back(*sha);
        } else {
            std::filesystem::remove(entry.path(), ec);
        }
    }
    return out;
}

ContentResult<void> ContentStore::remove_stray_chunks(std::span<const Digest> files) {
    auto known = db_->prepare("SELECT 1 FROM chunks WHERE sha256 = ?1");
    for (const Digest& sha : files) {
        const auto present = [&]() -> DbResult<bool> {
            ES_TRY(known);
            ES_TRY(known->reset());
            ES_TRY(known->bind_blob(1, bytes_of(sha)));
            return first_row(known);
        }();
        ES_TRY(present.transform_error(from_db));
        if (!*present) {
            std::error_code ec;
            std::filesystem::remove(dir_ / chunk_rel(sha), ec);
        }
    }
    return {};
}

ContentResult<void> ContentStore::gc_finish(Id run_id, UnixMs now, std::string_view error) {
    std::vector<std::pair<Id, Digest>> retired;
    ES_TRY(for_rows(*db_, "SELECT id, index_sha256 FROM package_versions WHERE state = 'retired'",
                    std::nullopt,
                    [&](const Statement& st) {
                        retired.emplace_back(st.column_int(0), digest_of(st.column_blob(1)));
                    })
               .transform_error(from_db));
    std::error_code ec;
    for (const auto& [id, index_sha] : retired) {
        std::filesystem::remove(dir_ / document_rel("indexes", index_sha), ec);
        std::filesystem::remove(dir_ / chunk_set_rel(id), ec);
    }
    std::filesystem::remove(dir_ / gc_list_rel(run_id), ec);
    // Kontenery SFC bez żadnego wycinka (ich chunki `gog_chunk` sprząta ten sam lub następny przebieg).
    ES_TRY(db_->execute("DELETE FROM sfc_containers WHERE NOT EXISTS "
                        "(SELECT 1 FROM chunks WHERE chunks.loc_sfc = sfc_containers.sha256)")
               .transform_error(from_db));
    auto upd = db_->prepare("UPDATE gc_runs SET phase = 'done', finished_at = ?2, error = ?3 WHERE id = ?1");
    const auto done = [&]() -> DbResult<void> {
        ES_TRY(upd);
        ES_TRY(upd->bind_int(1, run_id));
        ES_TRY(upd->bind_int(2, now));
        ES_TRY(error.empty() ? upd->bind_null(3) : upd->bind_text(3, error));
        return run(upd);
    };
    return done().transform_error(from_db);
}

// Plik md5c z własnym rozmiarem: ta sama treść bywa w kilku kompresjach GOG (5c-24).
ContentResult<std::vector<GogVerifyItem>> ContentStore::gog_verify_batch(UnixMs before, std::size_t limit,
                                                                         std::uint64_t max_bytes) {
    auto s = db_->prepare(
        "SELECT c.sha256, m.md5c, m.csize FROM chunks c JOIN chunk_md5c m ON m.sha256 = c.sha256 "
        "WHERE c.loc_kind = 'gog_chunk' AND (c.verified_at IS NULL OR c.verified_at < ?1) "
        "ORDER BY c.verified_at LIMIT ?2");
    const auto query = [&]() -> DbResult<std::vector<GogVerifyItem>> {
        ES_TRY(s);
        ES_TRY(s->bind_int(1, before));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(limit)));
        std::vector<GogVerifyItem> out;
        std::uint64_t bytes = 0;
        for (;;) {
            auto row = first_row(s);
            ES_TRY(row);
            if (!*row) {
                break;
            }
            GogVerifyItem it{digest_of(s->column_blob(0)), md5_of(s->column_blob(1)),
                             static_cast<std::uint64_t>(s->column_int(2))};
            if (!out.empty() && bytes + it.csize > max_bytes) {
                break;
            }
            bytes += it.csize;
            out.push_back(it);
        }
        std::ranges::sort(out, {}, &GogVerifyItem::md5c);  // bliskie odczyty na dysku
        return out;
    };
    return query().transform_error(from_db);
}

ContentResult<int> ContentStore::recheck_last_gog_chunks(std::int64_t window_ms) {
    const auto mark = [&]() -> DbResult<int> {
        auto s = db_->prepare(
            "UPDATE chunks SET verified_at = NULL WHERE loc_kind = 'gog_chunk' AND verified_at >= "
            "(SELECT max(verified_at) FROM chunks WHERE loc_kind = 'gog_chunk') - ?1");
        ES_TRY(s);
        ES_TRY(s->bind_int(1, window_ms));
        ES_TRY(run(s));
        return db_->changes();
    };
    return mark().transform_error(from_db);
}

ContentResult<void> ContentStore::mark_verified(std::span<const Digest> chunks, UnixMs now) {
    const auto mark = [&]() -> DbResult<void> {
        auto tx = db_->begin();
        ES_TRY(tx);
        auto s = db_->prepare("UPDATE chunks SET verified_at = ?2 WHERE sha256 = ?1");
        ES_TRY(s);
        for (const Digest& d : chunks) {
            ES_TRY(s->reset());
            ES_TRY(s->bind_blob(1, bytes_of(d)));
            ES_TRY(s->bind_int(2, now));
            ES_TRY(run(s));
        }
        return tx->commit();
    };
    return mark().transform_error(from_db);
}

ContentResult<std::optional<GogVerifyItem>> ContentStore::gog_chunk_named(const crypto::Md5Digest& md5c) {
    auto s = db_->prepare("SELECT sha256, csize FROM chunk_md5c WHERE md5c = ?1 LIMIT 1");
    const auto query = [&]() -> DbResult<std::optional<GogVerifyItem>> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(md5c)));
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return std::nullopt;
        }
        return GogVerifyItem{digest_of(s->column_blob(0)), md5c,
                             static_cast<std::uint64_t>(s->column_int(1))};
    };
    return query().transform_error(from_db);
}

ContentResult<std::vector<std::string>> ContentStore::drop_gog_chunk(const Digest& sha) {
    if (!gog_root_) {
        return fail(ContentErrc::invalid, "brak magazynu GOG");
    }
    // Chunk wprost i wycinki SFC, gdy to kontener: wersje, które z nich korzystają, trzeba pobrać ponownie.
    std::vector<Digest> used{sha};
    const auto slices = [&]() -> DbResult<void> {
        auto q = db_->prepare("SELECT sha256 FROM chunks WHERE loc_sfc = ?1");
        ES_TRY(q);
        ES_TRY(q->bind_blob(1, bytes_of(sha)));
        for (;;) {
            auto row = first_row(q);
            ES_TRY(row);
            if (!*row) {
                return {};
            }
            used.push_back(digest_of(q->column_blob(0)));
        }
    };
    ES_TRY(slices().transform_error(from_db));
    std::vector<std::pair<Id, std::string>> versions;
    ES_TRY(for_rows(*db_,
                    "SELECT id, package_id FROM package_versions WHERE state = 'current' AND package_id LIKE "
                    "'gog:%'",
                    std::nullopt,
                    [&](const Statement& st) { versions.emplace_back(st.column_int(0), st.column_text(1)); })
               .transform_error(from_db));
    std::vector<std::string> out;
    for (const auto& [id, package] : versions) {
        auto set = chunk_set(id);
        ES_TRY(set);
        if (std::ranges::any_of(used, [&](const Digest& d) { return set->contains(d); })) {
            out.push_back(package.substr(4));
        }
    }
    DbResult<void> removed;
    if (!leases_.remove_if_unleased(sha, [&] { removed = remove_gog_chunk(sha); })) {
        return std::vector<std::string>{};
    }
    ES_TRY(removed.transform_error(from_db));
    return out;
}

ContentResult<bool> ContentStore::is_sfc_slice(const Digest& sha) {
    auto s = db_->prepare("SELECT 1 FROM chunks WHERE sha256 = ?1 AND loc_kind = 'sfc_slice'");
    const auto query = [&]() -> DbResult<bool> {
        ES_TRY(s);
        ES_TRY(s->bind_blob(1, bytes_of(sha)));
        auto row = first_row(s);
        ES_TRY(row);
        return *row;
    };
    return query().transform_error(from_db);
}

}  // namespace es::srv::infra
