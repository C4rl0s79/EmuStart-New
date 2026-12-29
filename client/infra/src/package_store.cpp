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
    auto job = begin_job(p.package_id, "install", p.index_sha256, bytes_total, now_ms);
    if (!job) {
        return std::unexpected(std::move(job.error()));
    }
    if (auto c = tx->commit(); !c) {
        return std::unexpected(std::move(c.error()));
    }
    return *job;
}

db::DbResult<std::int64_t> PackageStore::begin_job(const std::string& package_id, const std::string& kind,
                                                   const crypto::Sha256Digest& index_sha256,
                                                   std::int64_t bytes_total, std::int64_t now_ms) {
    // Wznowienie: zadanie tego pakietu z tym samym indeksem; inny indeks = nowy plan od zera.
    auto find = db_->prepare("SELECT id, target_index_sha256 FROM jobs WHERE package_id = ?1 AND kind = ?2");
    if (!find || !find->bind_text(1, package_id) || !find->bind_text(2, kind)) {
        return std::unexpected(bind_error());
    }
    auto row = find->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    std::optional<std::int64_t> old;
    if (*row) {
        old = find->column_int(0);
        if (digest(find->column_blob(1)) == index_sha256) {
            return *old;
        }
    }
    auto ins = db_->prepare(
        "INSERT INTO jobs(package_id, kind, state, target_index_sha256, bytes_total, bytes_done, created_at, "
        "updated_at) VALUES(?1, ?2, 'running', ?3, ?4, 0, ?5, ?5) RETURNING id");
    if (!ins || !ins->bind_text(1, package_id) || !ins->bind_text(2, kind) ||
        !ins->bind_blob(3, bytes(index_sha256)) || !ins->bind_int(4, bytes_total) ||
        !ins->bind_int(5, now_ms)) {
        return std::unexpected(bind_error());
    }
    auto r = ins->step();
    if (!r || !*r) {
        return std::unexpected(r ? db::DbError{db::DbErrc::sql_error, 0, "brak id zadania"} : r.error());
    }
    const std::int64_t id = ins->column_int(0);
    if (auto done = ins->step(); !done) {
        return std::unexpected(std::move(done.error()));
    }
    if (old) {
        // Pliki pobrane dla poprzedniej wersji dalej należą do tej instalacji (usuwanie, anulowanie).
        // Ujemne numery: nie są plikami nowego planu, więc niczego nie uznają za gotowe.
        if (kind == "install") {
            auto keep = db_->prepare(
                "INSERT INTO job_files(job_id, file_idx, path, state) SELECT ?1, "
                "-row_number() OVER (ORDER BY path), path, min(state) FROM job_files WHERE job_id = ?2 "
                "GROUP BY path");
            if (!keep || !keep->bind_int(1, id) || !keep->bind_int(2, *old)) {
                return std::unexpected(bind_error());
            }
            if (auto k = run(keep); !k) {
                return std::unexpected(std::move(k.error()));
            }
        }
        if (auto d = drop_job(*old); !d) {
            return std::unexpected(std::move(d.error()));
        }
    }
    return id;
}

db::DbResult<void> PackageStore::drop_job(std::int64_t job_id) {
    auto journal = db_->prepare("DELETE FROM update_journal WHERE job_id = ?1");
    auto job = db_->prepare("DELETE FROM jobs WHERE id = ?1");
    if (!journal || !journal->bind_int(1, job_id) || !job || !job->bind_int(1, job_id)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(journal); !r) {
        return r;
    }
    return run(job);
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

db::DbResult<void> PackageStore::save_partial(std::int64_t job_id, std::int64_t file_idx,
                                              const std::string& path,
                                              const std::vector<std::uint8_t>& bitmap) {
    auto s = db_->prepare(
        "INSERT INTO job_files(job_id, file_idx, path, state, chunk_bitmap) VALUES(?1, ?2, ?3, 'partial', "
        "?4) "
        "ON CONFLICT(job_id, file_idx) DO UPDATE SET path = excluded.path, state = 'partial', "
        "chunk_bitmap = excluded.chunk_bitmap");
    if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, file_idx) || !s->bind_text(3, path) ||
        !s->bind_blob(4, std::as_bytes(std::span(bitmap)))) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

db::DbResult<std::optional<std::vector<std::uint8_t>>> PackageStore::partial(std::int64_t job_id,
                                                                             std::int64_t file_idx) {
    auto s = db_->prepare(
        "SELECT chunk_bitmap FROM job_files WHERE job_id = ?1 AND file_idx = ?2 AND state = 'partial'");
    if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, file_idx)) {
        return std::unexpected(bind_error());
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row) {
        return std::optional<std::vector<std::uint8_t>>{};
    }
    std::vector<std::uint8_t> out;
    for (const std::byte b : s->column_blob(0)) {
        out.push_back(static_cast<std::uint8_t>(b));
    }
    return std::optional<std::vector<std::uint8_t>>(std::move(out));
}

db::DbResult<std::optional<crypto::Sha256Digest>> PackageStore::done_digest(std::int64_t job_id,
                                                                            std::int64_t file_idx) {
    auto s = db_->prepare(
        "SELECT chunk_bitmap FROM job_files WHERE job_id = ?1 AND file_idx = ?2 AND state = 'done' "
        "AND length(chunk_bitmap) = 32");
    if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, file_idx)) {
        return std::unexpected(bind_error());
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    return *row ? std::optional(digest(s->column_blob(0))) : std::nullopt;
}

db::DbResult<std::set<std::int64_t>> PackageStore::done_files(std::int64_t job_id) {
    auto s =
        db_->prepare("SELECT file_idx FROM job_files WHERE job_id = ?1 AND state = 'done' AND file_idx >= 0");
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
                                        std::int64_t now_ms, const crypto::Sha256Digest* receipt) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto up = db_->prepare(
        "UPDATE packages_installed SET state = 'installed', installed_at = ?2, last_checked_at = ?2, "
        "install_manifest_sha256 = COALESCE(?3, install_manifest_sha256) WHERE package_id = ?1");
    if (!up || !up->bind_text(1, package_id) || !up->bind_int(2, now_ms) ||
        (receipt && !up->bind_blob(3, bytes(*receipt)))) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(up); !r) {
        return r;
    }
    if (auto r = drop_job(job_id); !r) {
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

db::DbResult<std::vector<std::pair<std::string, bool>>> PackageStore::downloaded(
    const std::string& package_id) {
    auto s = db_->prepare(
        "SELECT f.path, f.state = 'done' FROM job_files f JOIN jobs j ON j.id = f.job_id "
        "WHERE j.package_id = ?1 ORDER BY f.job_id, f.file_idx");
    if (!s || !s->bind_text(1, package_id)) {
        return std::unexpected(bind_error());
    }
    std::vector<std::pair<std::string, bool>> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.emplace_back(s->column_text(0), s->column_int(1) != 0);
    }
}

db::DbResult<void> PackageStore::remove(const std::string& package_id) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto journal = db_->prepare(
        "DELETE FROM update_journal WHERE job_id IN (SELECT id FROM jobs WHERE package_id = ?1)");
    if (!journal || !journal->bind_text(1, package_id)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(journal); !r) {
        return r;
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

db::DbResult<void> PackageStore::set_rel_dir(const std::string& package_id, const std::string& rel_dir) {
    auto s = db_->prepare("UPDATE packages_installed SET rel_dir = ?2 WHERE package_id = ?1");
    if (!s || !s->bind_text(1, package_id) || !s->bind_text(2, rel_dir)) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

db::DbResult<std::vector<PackageRef>> PackageStore::installed() {
    auto s = db_->prepare(
        "SELECT package_id, index_sha256 FROM packages_installed WHERE state = 'installed' ORDER BY "
        "package_id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::vector<PackageRef> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back(PackageRef{s->column_text(0), digest(s->column_blob(1))});
    }
}

db::DbResult<std::vector<std::string>> PackageStore::unfinished() {
    auto s = db_->prepare("SELECT package_id FROM packages_installed WHERE state = 'installing'");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::vector<std::string> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.emplace_back(s->column_text(0));
    }
}

db::DbResult<void> PackageStore::write_journal(std::int64_t job_id, const std::vector<JournalStep>& steps,
                                               const std::string& package_id,
                                               const std::optional<std::string>& selection_json) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    if (selection_json) {
        auto s = db_->prepare("UPDATE packages_installed SET selection_json = ?2 WHERE package_id = ?1");
        if (!s || !s->bind_text(1, package_id) || !s->bind_text(2, *selection_json)) {
            return std::unexpected(bind_error());
        }
        if (auto r = run(s); !r) {
            return r;
        }
    }
    for (const JournalStep& st : steps) {
        auto s = db_->prepare(
            "INSERT INTO update_journal(job_id, seq, op, path, state) VALUES(?1, ?2, ?3, ?4, 'pending')");
        if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, st.seq) || !s->bind_text(3, st.op) ||
            !s->bind_text(4, st.path)) {
            return std::unexpected(bind_error());
        }
        if (auto r = run(s); !r) {
            return r;
        }
    }
    return tx->commit();
}

db::DbResult<std::vector<JournalStep>> PackageStore::pending_steps(std::int64_t job_id) {
    auto s = db_->prepare(
        "SELECT seq, op, path FROM update_journal WHERE job_id = ?1 AND state = 'pending' ORDER BY seq");
    if (!s || !s->bind_int(1, job_id)) {
        return std::unexpected(bind_error());
    }
    std::vector<JournalStep> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back(JournalStep{s->column_int(0), s->column_text(1), s->column_text(2)});
    }
}

db::DbResult<void> PackageStore::step_done(std::int64_t job_id, std::int64_t seq) {
    auto s = db_->prepare("UPDATE update_journal SET state = 'done' WHERE job_id = ?1 AND seq = ?2");
    if (!s || !s->bind_int(1, job_id) || !s->bind_int(2, seq)) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

db::DbResult<void> PackageStore::commit_update(const std::string& package_id, std::int64_t job_id,
                                               const crypto::Sha256Digest& manifest_sha256,
                                               std::int64_t now_ms) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto up = db_->prepare(
        "UPDATE packages_installed SET index_sha256 = (SELECT target_index_sha256 FROM jobs WHERE id = ?2), "
        "install_manifest_sha256 = ?3, last_checked_at = ?4 WHERE package_id = ?1");
    if (!up || !up->bind_text(1, package_id) || !up->bind_int(2, job_id) ||
        !up->bind_blob(3, bytes(manifest_sha256)) || !up->bind_int(4, now_ms)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(up); !r) {
        return r;
    }
    if (auto r = drop_job(job_id); !r) {
        return r;
    }
    return tx->commit();
}

db::DbResult<void> PackageStore::abandon_update(const std::string& package_id, std::int64_t job_id) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(std::move(tx.error()));
    }
    auto s = db_->prepare("UPDATE packages_installed SET index_sha256 = zeroblob(32) WHERE package_id = ?1");
    if (!s || !s->bind_text(1, package_id)) {
        return std::unexpected(bind_error());
    }
    if (auto r = run(s); !r) {
        return r;
    }
    if (auto r = drop_job(job_id); !r) {
        return r;
    }
    return tx->commit();
}

db::DbResult<std::vector<PackageStore::UpdateJob>> PackageStore::update_jobs() {
    auto s = db_->prepare(
        "SELECT id, package_id, EXISTS(SELECT 1 FROM update_journal WHERE job_id = jobs.id) FROM jobs "
        "WHERE kind = 'update' ORDER BY id");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    std::vector<UpdateJob> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return out;
        }
        out.push_back(UpdateJob{s->column_int(0), s->column_text(1), s->column_int(2) != 0});
    }
}

db::DbResult<std::optional<std::int64_t>> UpdateStore::next_check_at() {
    auto s = db_->prepare("SELECT next_check_at FROM update_schedule WHERE id = 1");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row || s->column_is_null(0)) {
        return std::optional<std::int64_t>{};
    }
    return std::optional<std::int64_t>(s->column_int(0));
}

db::DbResult<std::optional<std::string>> UpdateStore::last_result() {
    return db_->query_text("SELECT last_result FROM update_schedule WHERE id = 1");
}

db::DbResult<void> UpdateStore::schedule(std::int64_t next_check_at, const std::string& last_result) {
    auto s = db_->prepare(
        "INSERT INTO update_schedule(id, next_check_at, last_result) VALUES(1, ?1, ?2) ON CONFLICT(id) DO "
        "UPDATE "
        "SET next_check_at = excluded.next_check_at, last_result = excluded.last_result");
    if (!s || !s->bind_int(1, next_check_at) || !s->bind_text(2, last_result)) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

db::DbResult<std::optional<std::string>> UpdateStore::setting(const std::string& key) {
    auto s = db_->prepare("SELECT value FROM settings WHERE key = ?1");
    if (!s || !s->bind_text(1, key)) {
        return std::unexpected(bind_error());
    }
    auto row = s->step();
    if (!row) {
        return std::unexpected(std::move(row.error()));
    }
    if (!*row) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>(s->column_text(0));
}

db::DbResult<void> UpdateStore::set_setting(const std::string& key, const std::string& value) {
    auto s = db_->prepare(
        "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = "
        "excluded.value");
    if (!s || !s->bind_text(1, key) || !s->bind_text(2, value)) {
        return std::unexpected(bind_error());
    }
    return run(s);
}

}  // namespace es::cli::infra
