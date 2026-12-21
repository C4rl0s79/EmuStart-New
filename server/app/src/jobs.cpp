#include "es/srv/app/jobs.hpp"

#include "es/srv/domain/jobs.hpp"

#include <exception>
#include <utility>

namespace es::srv::app {

namespace {

JobStep run_handler(const JobHandler& handler, JobContext& ctx) {
    try {
        return handler(ctx);
    } catch (const std::exception& e) {
        return {JobOutcome::retry, e.what()};
    } catch (...) {
        return {JobOutcome::retry, "nieznany wyjątek"};
    }
}

}  // namespace

infra::DbResult<std::optional<infra::JobRecord>> JobExecutor::run_one(domain::UnixMs now) {
    auto claimed = store_->claim_due(now);
    if (!claimed || !*claimed) {
        return claimed;
    }
    const infra::JobRecord job = std::move(**claimed);
    const auto it = handlers_.find(job.kind);
    JobStep step{JobOutcome::fatal, "brak obsługi zadania"};
    if (it != handlers_.end()) {
        board_.begin(job.kind, job.target, job.progress_phase, job.progress_done, job.progress_total);
        JobContext ctx(*store_, job, now, &board_);
        step = run_handler(it->second, ctx);
        board_.end();
    }
    infra::DbResult<bool> applied = false;
    switch (step.outcome) {
        case JobOutcome::done:
            applied = store_->complete(job.id, now);
            break;
        case JobOutcome::more:
            applied = store_->requeue(job.id, now, now + step.delay_ms);
            break;
        case JobOutcome::retry:
        case JobOutcome::fatal:
            applied = store_->fail(job.id, step.error, step.outcome == JobOutcome::fatal, now);
            break;
    }
    if (!applied) {
        return std::unexpected(std::move(applied.error()));
    }
    auto after = store_->find(job.id);
    if (!after) {
        return after;
    }
    if (!*after) {
        // Zadanie usunięte przez `purge_finished` w trakcie kroku: pętla ma wykonać kolejny obrót od razu.
        infra::JobRecord gone = job;
        gone.state = api::ServerJobState::cancelled;
        return std::optional<infra::JobRecord>{std::move(gone)};
    }
    return after;
}

infra::DbResult<void> Scheduler::tick(domain::UnixMs now) {
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    for (const ScheduleEntry& e : entries_) {
        auto last = store_->last_finished(e.kind, e.target);
        if (!last) {
            return std::unexpected(std::move(last.error()));
        }
        const domain::UnixMs run_at = domain::periodic_run_at(*last, e.interval_ms, now, unit(rng_));
        if (auto id = store_->enqueue(e.kind, e.target, e.priority, run_at, now); !id) {
            return std::unexpected(std::move(id.error()));
        }
    }
    return {};
}

}  // namespace es::srv::app
