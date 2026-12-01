#include "es/cli/infra/package_store.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>

namespace es::cli::infra {

namespace {

db::DbResult<void> run(db::DbResult<db::Statement>& s) {
    if (!s) {
        return std::unexpected(s.error());
    }
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return {};
        }
    }
}

std::span<const std::byte> bytes(const crypto::Sha256Digest& d) {
    return std::as_bytes(std::span(d));
}

crypto::Sha256Digest digest(const std::vector<std::byte>& b) {
    crypto::Sha256Digest d{};
    if (b.size() == d.size()) {
        std::ranges::transform(b, d.begin(), [](std::byte x) { return static_cast<std::uint8_t>(x); });
    }
    return d;
}

db::DbError bind_error() {
    return db::DbError{db::DbErrc::misuse, 0, "wiązanie parametrów pakietu"};
}

}  // namespace

db::DbResult<std::int64_t> PackageStore::begin(const InstalledPackage& p, std::int64_t bytes_total,
                                               std::int64_t now_ms) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto up = db_->prepare(
        "INSERT INTO packages_installed(package_id, kind, rel_dir, index_sha256, install_manifest_sha256, "
        "selection_json, state) VALUES(?1, ?2, ?3, ?4, ?5, ?6, 'installing') ON CONFLICT(package_id) DO "
        "UPDATE "
        "SET kind = excluded.kind, rel_dir = excluded.rel_dir, index_sha256 = excluded.index_sha256, "
        "install_manifest_sha256 = excluded.install_manifest_sha256, selection_json = "
        "excluded.selection_json, "
        "state = 'installing'");
    if (!up || !up->bind_text(1, p.package_id) || !up->bind_text(2, p.kind) || !up->bind_text(3, p.rel_dir) ||
        !up->bind_blob(4, bytes(p.index_sha256)) || !up->bind_blob(5, bytes(p.manifest_sha256)) ||
        !up->bind_text(6, p.selection_json)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(up); !r) {
        return std::unexpected(std::move(r.error()));
    }
    // Wznowienie: zadanie tego pakietu z tym samym indeksem; inny indeks = nowy plan od zera.
    auto find =
        db_->prepare("SELECT id, target_index_sha256 FROM jobs WHERE package_id = ?1 AND kind = 'install'");
    if (!find || !find->bind_text(1, p.package_id)) {
        return std::unexpected(bind_error());
    }
    auto row = find->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    std::optional<std::int64_t> job;
    if (*row) {
        const std::int64_t id = find->column_int(0);
        if (digest(find->column_blob(1)) == p.index_sha256) {
            job = id;
        } else {
            auto del = db_->prepare("DELETE FROM jobs WHERE id = ?1");
            if (!del || !del->bind_int(1, id)) {
                return std::unexpected(bind_error());
            }
            if (auto r = run(del); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
    }
    if (!job) {
        auto ins = db_->prepare(
            "INSERT INTO jobs(package_id, kind, state, target_index_sha256, bytes_total, bytes_done, "
            "created_at, "
            "updated_at) VALUES(?1, 'install', 'running', ?2, ?3, 0, ?4, ?4) RETURNING id");
        if (!ins || !ins->bind_text(1, p.package_id) || !ins->bind_blob(2, bytes(p.index_sha256)) ||
            !ins->bind_int(3, bytes_total) || !ins->bind_int(4, now_ms)) {
            return std::unexpected(bind_error());
        }
        auto r = ins->step();
        if (!r || !*r) {
            return std::unexpected(r ? db::DbError{db::DbErrc::sql_error, 0, "brak id zadania"} : r.error());
        }
        job = ins->column_int(0);
        if (auto done = ins->step(); !done) {
            return std::unexpected(std::move(done.error()));
        }
    }
    if (auto c = tx->commit(); !c) {
        return std::unexpected(std::move(c.error()));
    }
    return *job;
}

db::DbResult<void> PackageStore::file_done(std::int64_t job_id, std::int64_t file_idx,
                                           const std::string& path) {
    auto s = db_->prepare(
        "INSERT INTO job_files(job_id, file_idx, path, state) VALUES(?1, ?2, ?3, 'done') "
        "ON CONFLICT(job_id, file_idx) DO UPDATE SET path = excluded.path, state = 'done'");
    if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, file_idx) || !s->bind_text(3, path)) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

db::DbResult<std::set<std::int64_t>> PackageStore::done_files(std::int64_t job_id) {
    auto s = db_->prepare("SELECT file_idx FROM job_files WHERE job_id = ?1 AND state = 'done'");
    if (!s || !s->bind_int(1, job_id)) {
        return std::unexpected(bind_error());
    }
    std::set<std::int64_t> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.insert(s->column_int(0));
    }
}

db::DbResult<void> PackageStore::finish(const std::string& package_id, std::int64_t job_id,
                                        std::int64_t now_ms) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto up = db_->prepare(
        "UPDATE packages_installed SET state = 'installed', installed_at = ?2, last_checked_at = ?2 "
        "WHERE package_id = ?1");
    if (!up || !up->bind_text(1, package_id) || !up->bind_int(2, now_ms)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(up); !r) {
        return r;
    }
    auto del = db_->prepare("DELETE FROM jobs WHERE id = ?1");
    if (!del || !del->bind_int(1, job_id)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(del); !r) {
        return r;
    }
    return tx->commit();
}

db::DbResult<std::optional<InstalledPackage>> PackageStore::find(const std::string& package_id) {
    auto s = db_->prepare(
        "SELECT package_id, kind, rel_dir, index_sha256, install_manifest_sha256, selection_json, state "
        "FROM packages_installed WHERE package_id = ?1");
    if (!s || !s->bind_text(1, package_id)) {
        return std::unexpected(bind_error());
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row) {
        return std::optional<InstalledPackage>{};
    }
    return std::optional<InstalledPackage>(
        InstalledPackage{s->column_text(0), s->column_text(1), s->column_text(2), digest(s->column_blob(3)),
                         digest(s->column_blob(4)), s->column_text(5), s->column_text(6)});
}

db::DbResult<void> PackageStore::remove(const std::string& package_id) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto jobs = db_->prepare("DELETE FROM jobs WHERE package_id = ?1");
    auto pkg = db_->prepare("DELETE FROM packages_installed WHERE package_id = ?1");
    if (!jobs || !jobs->bind_text(1, package_id) || !pkg || !pkg->bind_text(1, package_id)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(jobs); !r) {
        return r;
    }
    if (auto r = run(pkg); !r) {
        return r;
    }
    return tx->commit();
}

}  // namespace es::cli::infra
