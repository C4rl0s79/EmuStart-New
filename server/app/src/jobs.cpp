#include "es/srv/app/jobs.hpp"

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
        JobContext ctx(*store_, job, now);
        step = run_handler(it->second, ctx);
    }
    infra::DbResult<bool> applied = false;
    switch (step.outcome) {
        case JobOutcome::done:
            applied = store_->complete(job.id, now);
            break;
        case JobOutcome::more:
            applied = store_->requeue(job.id, now);
            break;
        case JobOutcome::retry:
        case JobOutcome::fatal:
            applied = store_->fail(job.id, step.error, step.outcome == JobOutcome::fatal, now);
            break;
    }
    if (!applied) {
        return std::unexpected(std::move(applied.error()));
    }
    return store_->find(job.id);
}

}  // namespace es::srv::app
