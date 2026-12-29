#include "es/srv/infra/job_store.hpp"

#include "store_util.hpp"

#include "es/api/dto.hpp"
#include "es/srv/domain/jobs.hpp"

#include <algorithm>
#include <utility>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::opt_int;
using detail::run;
using domain::Id;
using domain::UnixMs;

// Kolumny w kolejności: id, kind, target, state, priority, attempts, next_run_at, progress_done,
// progress_total, error, created_at, updated_at, progress_phase.
JobRecord read_job(const Statement& s) {
    JobRecord j;
    j.id = s.column_int(0);
    j.kind = api::parse<api::ServerJobKind>(s.column_text(1)).value_or(api::ServerJobKind::gc);
    j.target = s.column_is_null(2) ? std::string{} : s.column_text(2);
    j.state = api::parse<api::ServerJobState>(s.column_text(3)).value_or(api::ServerJobState::failed);
    j.priority = static_cast<int>(opt_int(s, 4).value_or(0));
    j.attempts = static_cast<int>(opt_int(s, 5).value_or(0));
    j.next_run_at = opt_int(s, 6).value_or(0);
    j.progress_done = opt_int(s, 7).value_or(0);
    j.progress_total = opt_int(s, 8).value_or(0);
    if (!s.column_is_null(9)) {
        j.error = s.column_text(9);
    }
    j.created_at = opt_int(s, 10).value_or(0);
    j.updated_at = opt_int(s, 11).value_or(0);
    j.progress_phase = s.column_is_null(12) ? std::string{} : s.column_text(12);
    return j;
}

// Wynik UPDATE/DELETE jednego wiersza: true = zmieniony.
DbResult<bool> changed_one(Database& db, DbResult<Statement>& s) {
    ES_TRY(run(s));
    return db.changes() == 1;
}

DbResult<void> drop_checkpoints(Database& db, Id id) {
    auto s = db.prepare("DELETE FROM job_checkpoints WHERE job_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    return run(s);
}

}  // namespace

DbResult<Id> JobStore::enqueue(api::ServerJobKind kind, std::string_view target, int priority, UnixMs run_at,
                               UnixMs now, bool* created) {
    const auto active = [&]() -> DbResult<std::optional<Id>> {
        auto s = db_->prepare(
            "SELECT id FROM jobs WHERE kind = ?1 AND target = ?2 "
            "AND state IN ('queued', 'running', 'paused', 'retry_wait') LIMIT 1");
        ES_TRY(s);
        ES_TRY(s->bind_text(1, api::to_string(kind)));
        ES_TRY(s->bind_text(2, target));
        auto row = first_row(s);
        ES_TRY(row);
        return *row ? std::optional<Id>(s->column_int(0)) : std::nullopt;
    };
    if (created != nullptr) {
        *created = false;
    }
    // Najpierw bez blokady zapisu: harmonogram woła to co sekundę, a zadanie zwykle już jest.
    auto found = active();
    ES_TRY(found);
    if (*found) {
        return **found;
    }
    auto tx = db_->begin();
    ES_TRY(tx);
    found = active();  // ponownie pod blokadą: inny proces mógł dodać zadanie w międzyczasie
    ES_TRY(found);
    if (*found) {
        return **found;
    }
    if (created != nullptr) {
        *created = true;
    }
    auto ins = db_->prepare(
        "INSERT INTO jobs(kind, target, state, priority, attempts, next_run_at, progress_done, "
        "progress_total, "
        "created_at, updated_at) VALUES(?1, ?2, 'queued', ?3, 0, ?4, 0, 0, ?5, ?5)");
    ES_TRY(ins);
    ES_TRY(ins->bind_text(1, api::to_string(kind)));
    ES_TRY(ins->bind_text(2, target));
    ES_TRY(ins->bind_int(3, priority));
    ES_TRY(ins->bind_int(4, run_at));
    ES_TRY(ins->bind_int(5, now));
    ES_TRY(run(ins));
    const Id id = db_->last_insert_rowid();
    ES_TRY(tx->commit());
    return id;
}

DbResult<std::optional<JobRecord>> JobStore::active(api::ServerJobKind kind, std::string_view target) {
    auto s = db_->prepare(
        "SELECT id FROM jobs WHERE kind = ?1 AND target = ?2 "
        "AND state IN ('queued', 'running', 'paused', 'retry_wait') LIMIT 1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(kind)));
    ES_TRY(s->bind_text(2, target));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row) {
        return std::optional<JobRecord>{};
    }
    return find(s->column_int(0));
}

DbResult<std::optional<JobRecord>> JobStore::claim_due(UnixMs now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto pick = db_->prepare(
        "SELECT id FROM jobs WHERE state IN ('queued', 'retry_wait') AND next_run_at <= ?1 "
        "ORDER BY priority DESC, next_run_at, id LIMIT 1");
    ES_TRY(pick);
    ES_TRY(pick->bind_int(1, now));
    auto row = first_row(pick);
    ES_TRY(row);
    if (!*row) {
        return std::optional<JobRecord>{};
    }
    const Id id = pick->column_int(0);
    ES_TRY(pick->reset());
    auto upd = db_->prepare("UPDATE jobs SET state = 'running', updated_at = ?2 WHERE id = ?1");
    ES_TRY(upd);
    ES_TRY(upd->bind_int(1, id));
    ES_TRY(upd->bind_int(2, now));
    ES_TRY(run(upd));
    auto job = find(id);
    ES_TRY(job);
    ES_TRY(tx->commit());
    return job;
}

DbResult<std::optional<JobRecord>> JobStore::find(Id id) {
    auto s = db_->prepare(
        "SELECT id, kind, target, state, priority, attempts, next_run_at, progress_done, progress_total, "
        "error, created_at, updated_at, progress_phase FROM jobs WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row) {
        return std::optional<JobRecord>{};
    }
    return std::optional<JobRecord>{read_job(*s)};
}

DbResult<void> JobStore::set_progress(Id id, std::int64_t done, std::int64_t total, std::string_view phase,
                                      UnixMs now) {
    auto s = db_->prepare(
        "UPDATE jobs SET progress_done = ?2, progress_total = ?3, updated_at = ?4, progress_phase = ?5 "
        "WHERE id = ?1 AND state = 'running'");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, done));
    ES_TRY(s->bind_int(3, total));
    ES_TRY(s->bind_int(4, now));
    // Faza spoza kontraktu zablokowałaby w panelu całą listę zadań, a nie tylko opis tego jednego.
    ES_TRY(phase.empty() || !api::valid_job_phase(phase) ? s->bind_null(5) : s->bind_text(5, phase));
    return run(s);
}

DbResult<bool> JobStore::run_now(Id id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE jobs SET next_run_at = ?2, updated_at = ?2 "
        "WHERE id = ?1 AND state IN ('queued', 'retry_wait') AND next_run_at > ?2");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    return changed_one(*db_, s);
}

DbResult<bool> JobStore::start(Id id, UnixMs now) {
    auto resumed = resume(id, now);
    if (!resumed || *resumed) {
        return resumed;
    }
    return run_now(id, now);
}

DbResult<void> JobStore::raise_priority(Id id, int priority) {
    auto s = db_->prepare(
        "UPDATE jobs SET priority = ?2 WHERE id = ?1 AND priority < ?2 "
        "AND state IN ('queued', 'running', 'paused', 'retry_wait')");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, priority));
    return run(s);
}

DbResult<std::vector<Id>> JobStore::enqueue_batch(api::ServerJobKind kind,
                                                  std::span<const std::string> targets, int priority,
                                                  UnixMs run_at, UnixMs now) {
    std::vector<Id> out;
    out.reserve(targets.size());
    if (targets.empty()) {
        return out;
    }
    const std::string_view kind_str = api::to_string(kind);
    auto tx = db_->begin();
    ES_TRY(tx);
    auto find_s = db_->prepare(
        "SELECT id FROM jobs WHERE kind = ?1 AND target = ?2 "
        "AND state IN ('queued', 'running', 'paused', 'retry_wait') LIMIT 1");
    ES_TRY(find_s);
    auto ins_s = db_->prepare(
        "INSERT INTO jobs(kind, target, state, priority, attempts, next_run_at, progress_done, "
        "progress_total, created_at, updated_at) VALUES(?1, ?2, 'queued', ?3, 0, ?4, 0, 0, ?5, ?5)");
    ES_TRY(ins_s);
    auto prio_s = db_->prepare(
        "UPDATE jobs SET priority = ?2 WHERE id = ?1 AND priority < ?2 "
        "AND state IN ('queued', 'running', 'paused', 'retry_wait')");
    ES_TRY(prio_s);
    auto now_s = db_->prepare(
        "UPDATE jobs SET next_run_at = ?2, updated_at = ?2 WHERE id = ?1 "
        "AND state IN ('queued', 'retry_wait') AND next_run_at > ?2");
    ES_TRY(now_s);
    for (const std::string& target : targets) {
        ES_TRY(find_s->reset());
        ES_TRY(find_s->bind_text(1, kind_str));
        ES_TRY(find_s->bind_text(2, target));
        auto row = first_row(find_s);
        ES_TRY(row);
        if (*row) {
            const Id id = find_s->column_int(0);
            ES_TRY(find_s->reset());
            ES_TRY(prio_s->reset());
            ES_TRY(prio_s->bind_int(1, id));
            ES_TRY(prio_s->bind_int(2, priority));
            ES_TRY(run(prio_s));
            ES_TRY(now_s->reset());
            ES_TRY(now_s->bind_int(1, id));
            ES_TRY(now_s->bind_int(2, now));
            ES_TRY(run(now_s));
            out.push_back(id);
        } else {
            ES_TRY(ins_s->reset());
            ES_TRY(ins_s->bind_text(1, kind_str));
            ES_TRY(ins_s->bind_text(2, target));
            ES_TRY(ins_s->bind_int(3, priority));
            ES_TRY(ins_s->bind_int(4, run_at));
            ES_TRY(ins_s->bind_int(5, now));
            ES_TRY(run(ins_s));
            out.push_back(db_->last_insert_rowid());
        }
    }
    ES_TRY(tx->commit());
    return out;
}

DbResult<std::optional<std::string>> JobStore::checkpoint(Id id, std::string_view key) {
    auto s = db_->prepare("SELECT value FROM job_checkpoints WHERE job_id = ?1 AND key = ?2");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_text(2, key));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row || s->column_is_null(0)) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>{s->column_text(0)};
}

DbResult<void> JobStore::set_checkpoint(Id id, std::string_view key, std::string_view value) {
    auto st = db_->prepare("SELECT state FROM jobs WHERE id = ?1");
    ES_TRY(st);
    ES_TRY(st->bind_int(1, id));
    auto row = first_row(st);
    ES_TRY(row);
    if (!*row || st->column_text(0) != "running") {
        return {};
    }
    auto s = db_->prepare(
        "INSERT INTO job_checkpoints(job_id, key, value) VALUES(?1, ?2, ?3) "
        "ON CONFLICT(job_id, key) DO UPDATE SET value = excluded.value");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_text(2, key));
    ES_TRY(s->bind_text(3, value));
    return run(s);
}

DbResult<bool> JobStore::complete(Id id, UnixMs now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'completed', attempts = 0, error = NULL, updated_at = ?2 "
        "WHERE id = ?1 AND state = 'running'");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    auto done = changed_one(*db_, s);
    ES_TRY(done);
    if (*done) {
        ES_TRY(drop_checkpoints(*db_, id));
    }
    ES_TRY(tx->commit());
    return *done;
}

DbResult<bool> JobStore::requeue(Id id, UnixMs now, UnixMs run_at) {
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'queued', attempts = 0, error = NULL, "
        "next_run_at = CASE WHEN ?3 > ?2 THEN ?3 ELSE min(next_run_at, ?2) END, updated_at = ?2 "
        "WHERE id = ?1 AND state = 'running'");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(s->bind_int(3, run_at));
    return changed_one(*db_, s);
}

DbResult<bool> JobStore::fail(Id id, std::string_view error, bool permanent, UnixMs now) {
    auto job = find(id);
    ES_TRY(job);
    if (!*job || (*job)->state != api::ServerJobState::running) {
        return false;
    }
    const int attempts = (*job)->attempts + 1;
    const bool give_up = permanent || attempts >= domain::kJobMaxAttempts;
    auto s = db_->prepare(
        "UPDATE jobs SET state = ?2, attempts = ?3, error = ?4, next_run_at = ?5, updated_at = ?6 "
        "WHERE id = ?1 AND state = 'running'");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_text(2, give_up ? "failed" : "retry_wait"));
    ES_TRY(s->bind_int(3, attempts));
    ES_TRY(s->bind_text(4, error));
    ES_TRY(s->bind_int(5, give_up ? now : now + domain::job_retry_delay_ms(attempts)));
    ES_TRY(s->bind_int(6, now));
    return changed_one(*db_, s);
}

namespace {}  // namespace

DbResult<bool> JobStore::cancel(Id id, UnixMs now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'cancelled', updated_at = ?2 "
        "WHERE id = ?1 AND state IN ('queued', 'running', 'paused', 'retry_wait')");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    auto done = changed_one(*db_, s);
    ES_TRY(done);
    if (*done) {
        ES_TRY(drop_checkpoints(*db_, id));
    }
    ES_TRY(tx->commit());
    return *done;
}

DbResult<int> JobStore::cancel_kind(api::ServerJobKind kind, UnixMs now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto drop = db_->prepare(
        "DELETE FROM job_checkpoints WHERE job_id IN (SELECT id FROM jobs WHERE kind = ?1 "
        "AND state IN ('queued', 'running', 'paused', 'retry_wait'))");
    ES_TRY(drop);
    ES_TRY(drop->bind_text(1, api::to_string(kind)));
    ES_TRY(run(drop));
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'cancelled', updated_at = ?2 "
        "WHERE kind = ?1 AND state IN ('queued', 'running', 'paused', 'retry_wait')");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(kind)));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(run(s));
    const int n = db_->changes();
    ES_TRY(tx->commit());
    return n;
}

DbResult<int> JobStore::cancel_queued(UnixMs now, std::optional<api::ServerJobKind> kind) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto drop = db_->prepare(
        "DELETE FROM job_checkpoints WHERE job_id IN (SELECT id FROM jobs WHERE (?1 IS NULL OR kind = ?1) "
        "AND state IN ('queued', 'paused', 'retry_wait'))");
    ES_TRY(drop);
    ES_TRY(kind ? drop->bind_text(1, api::to_string(*kind)) : drop->bind_null(1));
    ES_TRY(run(drop));
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'cancelled', updated_at = ?2 "
        "WHERE (?1 IS NULL OR kind = ?1) AND state IN ('queued', 'paused', 'retry_wait')");
    ES_TRY(s);
    ES_TRY(kind ? s->bind_text(1, api::to_string(*kind)) : s->bind_null(1));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(run(s));
    const int n = db_->changes();
    ES_TRY(tx->commit());
    return n;
}

DbResult<int> JobStore::purge_finished(std::optional<api::ServerJobKind> kind) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare(
        "DELETE FROM jobs WHERE (?1 IS NULL OR kind = ?1) "
        "AND state IN ('completed', 'cancelled', 'failed') "
        // Ostatnie zakończone zadanie okresowe (bez celu) zostaje: z niego harmonogram liczy następny termin.
        "AND NOT (target = '' AND updated_at = (SELECT MAX(k.updated_at) FROM jobs k WHERE k.kind = "
        "jobs.kind "
        "AND k.target = '' AND k.state IN ('completed', 'cancelled', 'failed')))");
    ES_TRY(s);
    ES_TRY(kind ? s->bind_text(1, api::to_string(*kind)) : s->bind_null(1));
    ES_TRY(run(s));
    const int n = db_->changes();
    ES_TRY(tx->commit());
    return n;
}

DbResult<std::optional<UnixMs>> JobStore::last_finished(api::ServerJobKind kind, std::string_view target) {
    auto s = db_->prepare(
        "SELECT MAX(updated_at) FROM jobs WHERE kind = ?1 AND target = ?2 "
        "AND state IN ('completed', 'failed', 'cancelled')");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(kind)));
    ES_TRY(s->bind_text(2, target));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? opt_int(*s, 0) : std::optional<UnixMs>{};
}

DbResult<std::vector<JobRecord>> JobStore::list(std::optional<api::ServerJobState> state,
                                                std::optional<api::ServerJobKind> kind, std::size_t limit) {
    auto s = db_->prepare(
        "SELECT id, kind, target, state, priority, attempts, next_run_at, progress_done, progress_total, "
        "error, created_at, updated_at, progress_phase FROM jobs WHERE (?1 IS NULL OR state = ?1) AND (?2 IS "
        "NULL OR kind = "
        "?2) "
        "ORDER BY id DESC LIMIT ?3");
    ES_TRY(s);
    ES_TRY(state ? s->bind_text(1, api::to_string(*state)) : s->bind_null(1));
    ES_TRY(kind ? s->bind_text(2, api::to_string(*kind)) : s->bind_null(2));
    ES_TRY(s->bind_int(3, static_cast<std::int64_t>(limit)));
    std::vector<JobRecord> out;
    for (;;) {
        auto row = first_row(s);
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(read_job(*s));
    }
}

DbResult<bool> JobStore::pause(Id id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'paused', updated_at = ?2 "
        "WHERE id = ?1 AND state IN ('queued', 'running', 'retry_wait')");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    return changed_one(*db_, s);
}

DbResult<bool> JobStore::resume(Id id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'queued', next_run_at = ?2, updated_at = ?2 WHERE id = ?1 AND state = "
        "'paused'");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    return changed_one(*db_, s);
}

DbResult<bool> JobStore::retry(Id id, UnixMs now) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto job = find(id);
    ES_TRY(job);
    if (!*job || (*job)->state != api::ServerJobState::failed) {
        return false;
    }
    // To samo zadanie już czeka albo trwa (np. dodał je harmonogram): rusza ono, bez drugiego obok.
    auto other = active((*job)->kind, (*job)->target);
    ES_TRY(other);
    if (*other) {
        ES_TRY(start((*other)->id, now));
    } else {
        auto s = db_->prepare(
            "UPDATE jobs SET state = 'queued', attempts = 0, error = NULL, next_run_at = ?2, updated_at = ?2 "
            "WHERE id = ?1");
        ES_TRY(s);
        ES_TRY(s->bind_int(1, id));
        ES_TRY(s->bind_int(2, now));
        ES_TRY(run(s));
    }
    ES_TRY(tx->commit());
    return true;
}

DbResult<bool> JobStore::any_started(std::span<const api::ServerJobKind> kinds, UnixMs now) {
    auto s = db_->prepare(
        "SELECT 1 FROM jobs WHERE kind = ?1 AND target IS NOT 'checksums' AND (state = 'running' "
        "OR (state IN ('queued', 'retry_wait') AND next_run_at <= ?2) "
        "OR (state IN ('queued', 'paused', 'retry_wait') AND (attempts > 0 OR progress_phase IS NOT NULL "
        "OR progress_done > 0 OR progress_total > 0 "
        "OR EXISTS (SELECT 1 FROM job_checkpoints c WHERE c.job_id = jobs.id)))) LIMIT 1");
    ES_TRY(s);
    for (const api::ServerJobKind kind : kinds) {
        ES_TRY(s->reset());
        ES_TRY(s->bind_text(1, api::to_string(kind)));
        ES_TRY(s->bind_int(2, now));
        auto row = first_row(s);
        ES_TRY(row);
        if (*row) {
            return true;
        }
    }
    return false;
}

DbResult<int> JobStore::recover_running(UnixMs now) {
    auto s = db_->prepare(
        "UPDATE jobs SET state = 'queued', next_run_at = min(next_run_at, ?1), updated_at = ?1 "
        "WHERE state = 'running'");  // restart serwera nie oddaje miejsca w kolejce
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    ES_TRY(run(s));
    return db_->changes();
}

}  // namespace es::srv::infra
