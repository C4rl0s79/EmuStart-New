#include "es/srv/emu/rom_package.hpp"

#include "es/catalog/xbox_disc.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/emu_package.hpp"
#include "es/srv/emu/rom_indexer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kTarget = "variant:";
constexpr std::size_t kMaxFailed = 1000;

}  // namespace

bool RomFile::unchanged() const {
    const auto meta = inspect_ntfs_file(path);
    return meta && !meta->is_reparse && meta->file_id == file_id && meta->vol_serial == volume &&
           meta->size == size && meta->mtime_ns == mtime_ns;
}

std::string RomFile::version() const {
    // Numer pliku: podmiana na inny plik o tym samym rozmiarze i dacie to też nowa wersja.
    const auto id = std::bit_cast<std::array<std::uint64_t, 2>>(file_id);
    const auto identity =
        std::format("{}:{}:{}:{}:{}:{}:{}", volume, id[0], id[1], object_id, size, mtime_ns, pkg_path);
    // Wysyłany kawałek to inna treść niż cały plik, więc przerwane pobieranie całego zacznie się od nowa.
    return std::format("{:016x}", object_id) +
           crypto::to_hex(crypto::sha256(skip == 0 ? identity : std::format("{}:{}", identity, skip)));
}

std::expected<std::vector<RomFile>, std::string> rom_files(db::Database& db, std::int64_t variant_id,
                                                           std::int64_t object_id) {
    // Range reads start at the indexed object, even for games with thousands of files.
    constexpr db::Sql all =
        "SELECT f.pkg_path, f.object_id, CASE WHEN o.state = 'ok' THEN o.sha256 END, o.size, r.path, "
        "p.rel_path, o.mtime_ns, o.vol_serial, o.file_id "
        "FROM rom_files f JOIN file_objects o ON o.id = f.object_id "
        "LEFT JOIN root_file_paths p ON p.object_id = o.id LEFT JOIN library_roots r ON r.id = p.root_id "
        "WHERE f.variant_id = ?1 ORDER BY f.pkg_path";
    constexpr db::Sql one =
        "SELECT f.pkg_path, f.object_id, CASE WHEN o.state = 'ok' THEN o.sha256 END, o.size, r.path, "
        "p.rel_path, o.mtime_ns, o.vol_serial, o.file_id "
        "FROM rom_files f INDEXED BY rom_files_object JOIN file_objects o ON o.id = f.object_id "
        "LEFT JOIN root_file_paths p ON p.object_id = o.id LEFT JOIN library_roots r ON r.id = p.root_id "
        "WHERE f.variant_id = ?1 AND f.object_id = ?2 ORDER BY f.pkg_path";
    auto st = db.prepare(object_id ? one : all);
    if (!st || !st->bind_int(1, variant_id) || (object_id && !st->bind_int(2, object_id))) {
        return std::unexpected("pliki wersji: baza");
    }
    std::vector<RomFile> out;
    while (true) {
        const auto row = st->step();
        if (!row) {
            return std::unexpected("pliki wersji: baza");
        }
        if (!*row) {
            return out;
        }
        std::string pkg = st->column_text(0);
        if (!out.empty() && out.back().pkg_path == pkg) {
            continue;  // druga ścieżka tego samego pliku (hardlink)
        }
        RomFile f;
        f.pkg_path = std::move(pkg);
        f.volume = static_cast<std::uint64_t>(st->column_int(7));
        const auto id = st->column_blob(8);
        if (id.size() == f.file_id.size()) {
            std::memcpy(f.file_id.data(), id.data(), id.size());
        }
        f.mtime_ns = st->column_int(6);
        f.object_id = st->column_int(1);
        if (const auto sha = st->column_blob(2); sha.size() == crypto::Sha256Digest{}.size()) {
            f.sha256.emplace();
            std::memcpy(f.sha256->data(), sha.data(), sha.size());
        }
        f.size = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st->column_int(3)));
        if (!st->column_is_null(4)) {
            f.root = common::path_of(st->column_text(4));
            f.path = f.root / common::path_of(st->column_text(5));
        }
        out.push_back(std::move(f));
    }
}

void skip_video(std::vector<RomFile>& files) {
    for (RomFile& f : files) {
        const std::string ext = common::utf8_of(f.path.extension());
        if (ext != ".iso" && ext != ".ISO" && ext != ".xiso") {
            continue;
        }
        if (std::ifstream in(f.path, std::ios::binary); in) {
            const std::uint64_t start = catalog::xbox_game_start(in);
            f.skip = start < f.size ? start : 0;  // rozmiar w bazie bywa sprzed podmiany pliku
        }
    }
}

void refresh_rom_files(db::Database& db, std::vector<RomFile>& files, std::int64_t now_ms) {
    // Skan nie wchodzi w dowiązania, więc odświeżenie też nie przyjmuje pliku spoza folderu biblioteki.
    const auto linked = [](const RomFile& f) {
        for (fs::path dir = f.path.parent_path(); dir != f.root; dir = dir.parent_path()) {
            const auto meta = inspect_ntfs_file(dir);
            if (!meta || meta->is_reparse || dir == dir.parent_path()) {
                return true;
            }
        }
        return false;
    };
    std::vector<std::pair<RomFile*, NtfsFileMeta>> changed;
    app::DbLock::unlocked([&] {
        for (RomFile& f : files) {
            if (f.path.empty() || f.unchanged()) {
                continue;
            }
            if (auto meta = inspect_ntfs_file(f.path); meta && !meta->is_reparse && !linked(f)) {
                changed.emplace_back(&f, *meta);
            }
        }
    });
    for (const auto& [f, meta] : changed) {
        // Zajęty numer pliku (drugi rekord) rozstrzyga skan.
        auto st = db.prepare(
            "UPDATE OR IGNORE file_objects SET size=?1, mtime_ns=?2, vol_serial=?3, file_id=?4, sha256=NULL, "
            "crc32=NULL, sha1=NULL, state='changed', indexed_at=?5 WHERE id=?6");
        if (!st || !st->bind_int(1, static_cast<std::int64_t>(meta.size)) ||
            !st->bind_int(2, meta.mtime_ns) || !st->bind_int(3, static_cast<std::int64_t>(meta.vol_serial)) ||
            !st->bind_blob(4, meta.file_id) || !st->bind_int(5, now_ms) || !st->bind_int(6, f->object_id) ||
            !st->step() || db.changes() == 0) {
            continue;
        }
        f->size = meta.size;
        f->mtime_ns = meta.mtime_ns;
        f->volume = meta.vol_serial;
        f->file_id = meta.file_id;
        f->sha256.reset();
    }
}

namespace {

// Pliki bieżącej wersji pakietu; nullopt = pakietu jeszcze nie ma.
std::expected<std::optional<manifest::EsManifest>, std::string> current_files(db::Database& db,
                                                                              infra::ContentStore& store,
                                                                              std::int64_t variant_id) {
    auto st = db.prepare("SELECT id FROM package_versions WHERE package_id = ?1 AND state = 'current'");
    if (!st || !st->bind_text(1, "rom:" + std::to_string(variant_id))) {
        return std::unexpected("wersja pakietu: baza");
    }
    const auto row = st->step();
    if (!row) {
        return std::unexpected("wersja pakietu: baza");
    }
    if (!*row) {
        return std::nullopt;
    }
    auto m = store.single_manifest(st->column_int(0));
    if (!m) {
        return std::nullopt;  // dokument zniknął albo jest uszkodzony: pakiet powstanie od nowa
    }
    return std::move(*m);
}

}  // namespace

std::string rom_job_target(std::int64_t variant_id) {
    return std::string(kTarget) + std::to_string(variant_id);
}

std::optional<std::int64_t> rom_job_variant(std::string_view target) {
    if (!target.starts_with(kTarget)) {
        return std::nullopt;
    }
    target.remove_prefix(kTarget.size());
    std::int64_t id = 0;
    const auto [end, ec] = std::from_chars(target.data(), target.data() + target.size(), id);
    return ec == std::errc{} && end == target.data() + target.size() ? std::optional(id) : std::nullopt;
}

struct RomPackager::Build {
    struct Hashed {
        std::uint64_t size = 0;
        std::int64_t mtime_ns = 0;
        crypto::Sha256Digest sha256{};
        std::vector<manifest::Chunk> chunks;
    };
    std::vector<RomFile> files;
    std::vector<Hashed> hashed;
    std::ifstream in;  // plik `files[hashed.size()]` w trakcie
    Hashed now;
    crypto::Sha256 whole;
    std::uint64_t read = 0;  // bajty tego pliku
    std::uint64_t done = 0;  // bajty wszystkich plików

    // Czyta najwyżej jeden chunk; błąd = plik niedostępny albo zmieniony w trakcie.
    std::expected<void, std::string> advance(std::vector<char>& buffer, bool legacy = true) {
        const RomFile& f = files[hashed.size()];
        const auto broken = [&f](const char* why) {
            return std::unexpected("plik " + f.pkg_path + ": " + why);
        };
        if (!in.is_open()) {
            const auto mtime = infra::ContentStore::file_mtime_ns(f.path);
            in.open(f.path, std::ios::binary | std::ios::ate);
            if (!mtime || !in) {
                return broken("niedostępny");
            }
            now = {static_cast<std::uint64_t>(static_cast<std::streamoff>(in.tellg())), *mtime, {}, {}};
            in.seekg(0);
            whole = crypto::Sha256{};
            read = 0;
        }
        if (read < now.size) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), now.size - read));
            in.read(buffer.data(), static_cast<std::streamsize>(n));
            if (!in) {
                return broken("błąd odczytu");
            }
            const std::string_view piece(buffer.data(), n);
            whole.update(piece);
            if (legacy) {
                now.chunks.push_back({crypto::sha256(piece), read, n, n, api::ChunkCompression::none});
            }
            read += n;
            done += n;
        }
        if (read == now.size) {
            in.close();
            in.clear();
            if (infra::ContentStore::file_mtime_ns(f.path) != now.mtime_ns) {
                return broken("zmienił się w trakcie odczytu");
            }
            now.sha256 = whole.finalize();
            hashed.push_back(std::move(now));
        }
        return {};
    }
};

RomPackager::RomPackager(db::Database& db, infra::ContentStore& store) noexcept : db_(&db), store_(&store) {}
RomPackager::~RomPackager() = default;

std::expected<RomStep, std::string> RomPackager::checksum_step(std::int64_t now_ms,
                                                               std::chrono::milliseconds budget) {
    const auto more = [&] {
        const std::uint64_t done = checksum_done_ + (checksum_ ? checksum_->done : 0);
        return RomStep{false, done, std::max(checksum_total_, done)};
    };
    if (!checksum_) {
        if (cursor_ == 0) {
            auto sum = db_->prepare(
                "SELECT COALESCE(SUM(size), 0) FROM file_objects WHERE state = 'changed' "
                "AND id IN (SELECT object_id FROM rom_files)");
            if (!sum || !sum->step().value_or(false)) {
                return std::unexpected("sumy plików gier: baza");
            }
            checksum_done_ = 0;
            checksum_total_ = static_cast<std::uint64_t>(sum->column_int(0));
        }
        auto q = db_->prepare(
            "SELECT o.id, f.variant_id, o.size FROM file_objects o JOIN rom_files f ON f.object_id=o.id "
            "WHERE o.state='changed' AND o.id>?1 ORDER BY o.id LIMIT 1");
        if (!q || !q->bind_int(1, cursor_)) {
            return std::unexpected("sumy plików gier: zapytanie");
        }
        const auto row = q->step();
        if (!row) {
            return std::unexpected("sumy plików gier: odczyt");
        }
        if (!*row) {
            cursor_ = 0;
            return RomStep{true, checksum_total_, checksum_total_};
        }
        cursor_ = q->column_int(0);
        const auto size = static_cast<std::uint64_t>(q->column_int(2));
        const auto files = rom_files(*db_, q->column_int(1), cursor_);
        if (!files) {
            return std::unexpected(files.error());
        }
        const auto file = std::ranges::find(*files, cursor_, &RomFile::object_id);
        if (file == files->end() || file->path.empty()) {
            checksum_done_ += size;
            return more();
        }
        checksum_ = std::make_unique<Build>();
        checksum_->files.push_back(*file);
    }
    auto& b = *checksum_;
    const auto& file = b.files.front();
    const auto valid = app::DbLock::unlocked([&] {
        if (!b.in.is_open() && !file.unchanged()) {
            return false;
        }
        std::vector<char> buffer(infra::ContentStore::kRootChunk);
        const auto until = std::chrono::steady_clock::now() + budget;
        do {
            if (!b.advance(buffer, false)) {
                return false;
            }
            if (!b.hashed.empty()) {
                return file.unchanged();
            }
        } while (std::chrono::steady_clock::now() < until);
        return true;
    });
    if (!valid) {
        checksum_done_ += file.size;
        checksum_.reset();  // zostaje `changed` do następnego skanu
        return more();
    }
    if (b.hashed.empty()) {
        return more();
    }
    auto update = db_->prepare(
        "UPDATE file_objects SET sha256=?1, indexed_at=?2, state='ok' "
        "WHERE id=?3 AND size=?4 AND mtime_ns=?5 AND state='changed' AND file_id=?6 AND vol_serial=?7");
    if (!update || !update->bind_blob(1, std::as_bytes(std::span(b.hashed.front().sha256))) ||
        !update->bind_int(2, now_ms) || !update->bind_int(3, file.object_id) ||
        !update->bind_int(4, static_cast<std::int64_t>(file.size)) || !update->bind_int(5, file.mtime_ns) ||
        !update->bind_blob(6, file.file_id) || !update->bind_int(7, static_cast<std::int64_t>(file.volume)) ||
        !update->step()) {
        checksum_.reset();
        return std::unexpected("sumy plików gier: zapis");
    }
    checksum_done_ += file.size;
    checksum_.reset();
    return more();
}

std::expected<RomState, std::string> RomPackager::state(std::int64_t variant_id, std::int64_t now_ms) {
    if (const auto it = active_.find(variant_id); it != active_.end()) {
        return RomState{RomReadiness::preparing, it->second.done, it->second.total, {}};
    }
    const auto files = rom_files(*db_, variant_id);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (files->empty() || std::ranges::any_of(*files, [](const RomFile& f) { return f.path.empty(); })) {
        return RomState{};
    }
    if (std::ranges::all_of(*files, [](const RomFile& f) { return f.sha256.has_value(); })) {
        const auto current = current_files(*db_, *store_, variant_id);
        if (!current) {
            return std::unexpected(current.error());
        }
        if (*current) {
            std::map<std::string_view, crypto::Sha256Digest> packed;
            for (const manifest::File& m : (*current)->files) {
                packed.emplace(m.path, m.sha256);
            }
            if (packed.size() == files->size() && std::ranges::all_of(*files, [&](const RomFile& f) {
                    const auto it = packed.find(f.pkg_path);
                    return it != packed.end() && it->second == *f.sha256;
                })) {
                return RomState{RomReadiness::ready, 0, 0, {}};
            }
        }
    }
    if (const auto it = failed_.find(variant_id);
        it != failed_.end() && now_ms - it->second.second < kRetryAfterMs) {
        return RomState{RomReadiness::failed, 0, 0, it->second.first};
    }
    RomState out{RomReadiness::preparing, 0, 0, {}};
    for (const RomFile& f : *files) {
        out.total += f.size;
    }
    return out;
}

std::expected<RomStep, std::string> RomPackager::step(std::int64_t variant_id, std::int64_t now_ms,
                                                      std::chrono::milliseconds budget) {
    const auto failed = [&](std::string why) {
        active_.erase(variant_id);
        if (failed_.size() >= kMaxFailed) {
            failed_.clear();
        }
        failed_.insert_or_assign(variant_id, std::pair(why, now_ms));
        return std::unexpected(std::move(why));
    };
    auto it = active_.find(variant_id);
    if (it == active_.end()) {
        const auto ready = state(variant_id, now_ms);
        if (!ready) {
            return failed(ready.error());
        }
        if (ready->readiness == RomReadiness::missing) {
            return failed("wersja gry bez plików na dysku");
        }
        if (ready->readiness == RomReadiness::ready) {
            return RomStep{true, 0, 0};
        }
        auto files = rom_files(*db_, variant_id);
        if (!files) {
            return failed(files.error());
        }
        for (const RomFile& f : *files) {
            // Przed czytaniem gigabajtów, nie po nim.
            if (const auto safe = common::safe_rel(f.pkg_path); !safe || *safe != f.pkg_path) {
                return failed("niedozwolona nazwa pliku " + f.pkg_path);
            }
        }
        failed_.erase(variant_id);
        Active a;
        for (const RomFile& f : *files) {
            a.total += f.size;
        }
        a.build = std::make_unique<Build>();
        a.build->files = std::move(*files);
        it = active_.emplace(variant_id, std::move(a)).first;
    }
    Build& build = *it->second.build;
    const auto read = app::DbLock::unlocked([&]() -> std::expected<void, std::string> {
        std::vector<char> buffer(infra::ContentStore::kRootChunk);
        const auto until = std::chrono::steady_clock::now() + budget;
        do {
            if (build.hashed.size() == build.files.size()) {
                break;
            }
            if (auto r = build.advance(buffer); !r) {
                return r;
            }
        } while (std::chrono::steady_clock::now() < until);
        return {};
    });
    if (!read) {
        return failed(read.error());
    }
    it->second.done = build.done;
    it->second.total = std::max(it->second.total, build.done);
    const RomStep out{build.hashed.size() == build.files.size(), it->second.done, it->second.total};
    if (out.finished) {
        if (auto r = publish_build(variant_id, build, now_ms); !r) {
            return failed(r.error());
        }
        active_.erase(it);
    }
    return out;
}

std::expected<void, std::string> RomPackager::publish_build(std::int64_t variant_id, Build& build,
                                                            std::int64_t now_ms) {
    std::vector<manifest::File> files;
    for (std::size_t i = 0; i < build.files.size(); ++i) {
        Build::Hashed& h = build.hashed[i];
        auto st = db_->prepare(
            "UPDATE file_objects SET size = ?1, mtime_ns = ?2, sha256 = ?3, state = 'ok', indexed_at = ?4 "
            "WHERE id = ?5 AND ((size = ?6 AND mtime_ns = ?7) OR (size = ?1 AND mtime_ns = ?2))");
        if (!st || !st->bind_int(1, static_cast<std::int64_t>(h.size)) || !st->bind_int(2, h.mtime_ns) ||
            !st->bind_blob(3, std::as_bytes(std::span(h.sha256))) || !st->bind_int(4, now_ms) ||
            !st->bind_int(5, build.files[i].object_id) ||
            !st->bind_int(6, static_cast<std::int64_t>(build.files[i].size)) ||
            !st->bind_int(7, build.files[i].mtime_ns) || !st->step()) {
            return std::unexpected("zapis sum: baza");
        }
        if (db_->changes() == 0) {  // skan znalazł w tym czasie inną treść
            return std::unexpected("plik gry zmienił się w trakcie liczenia");
        }
        files.push_back({build.files[i].pkg_path, h.size, h.sha256, {}, std::move(h.chunks)});
    }
    auto m = manifest::make_manifest({api::UnitKind::files, "files"}, files);
    if (!m) {
        return std::unexpected("manifest: " + m.error().detail);
    }
    const auto current = current_files(*db_, *store_, variant_id);
    if (!current) {
        return std::unexpected(current.error());
    }
    if (*current && (*current)->files == m->files) {
        return {};  // zmieniła się tylko data pliku
    }
    auto st = db_->prepare("SELECT system_id, name FROM rom_variants WHERE id = ?1");
    if (!st || !st->bind_int(1, variant_id)) {
        return std::unexpected("wersja gry: baza");
    }
    const auto row = st->step();
    if (!row || !*row) {
        return std::unexpected("wersja gry zniknęła");
    }
    Package p;
    p.kind = api::PackageKind::rom;
    p.id = "rom:" + std::to_string(variant_id);
    p.title = st->column_text(1);
    p.install_dir = std::to_string(variant_id);
    p.source_type = api::ReleaseSourceType::rom_index;
    // `built_at`: powrót do dawnej treści daje nowy indeks, a nie wycofaną już wersję.
    p.source_fields = {{"built_at", now_ms}, {"system", st->column_text(0)}};
    p.root_files = true;
    if (auto v = publish(*store_, std::move(p), std::move(files), now_ms); !v) {
        return std::unexpected(v.error());
    }
    return {};
}

}  // namespace es::srv::emu
