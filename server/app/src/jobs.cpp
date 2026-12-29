#include "es/srv/app/jobs.hpp"

#include "es/api/job_text.hpp"
#include "es/srv/domain/jobs.hpp"

#include <chrono>
#include <exception>
#include <format>
#include <iostream>
#include <sstream>
#include <string>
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

// Log zadań w oknie i pliku serwera (5d-19): koniec zadania, błąd albo krok ≥ `kSlowStepMs`. Pobieranie GOG
// pisze własne linie (paczki, etapy) — tu pomijane.
constexpr std::int64_t kSlowStepMs = 10'000;

void log_step(const infra::JobRecord& job, const JobStep& step, std::int64_t ms) {
    if (job.kind == api::ServerJobKind::gog_ingest ||
        (step.outcome == JobOutcome::more && ms < kSlowStepMs)) {
        return;
    }
    std::string line = "es-server: zadanie " + std::string(api::job_kind_text(job.kind));
    if (!job.target.empty()) {
        line += " " + job.target;
    }
    line += std::format(": krok {:.1f} s", static_cast<double>(ms) / 1000.0);
    if (!job.progress_phase.empty()) {
        line += ", faza " + std::string(api::job_phase_text(job.progress_phase));
    }
    switch (step.outcome) {
        case JobOutcome::done:
            line += " — zakonczone";
            break;
        case JobOutcome::retry:
            line += " — ponowienie: " + step.error;
            break;
        case JobOutcome::fatal:
            line += " — blad: " + step.error;
            break;
        case JobOutcome::more:
            break;
    }
    std::cerr << line << '\n';
}

}  // namespace

infra::DbResult<std::set<std::string, std::less<>>> JobContext::done_items() {
    auto text = checkpoint("items");
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    std::set<std::string, std::less<>> out;
    std::istringstream in(text->value_or(std::string{}));
    for (std::string line; std::getline(in, line);) {
        out.insert(std::move(line));
    }
    return out;
}

infra::DbResult<void> JobContext::set_done_items(const std::set<std::string, std::less<>>& items) {
    std::string text;
    for (const std::string& item : items) {
        text += item;
        text += '\n';
    }
    return set_checkpoint("items", text);
}

infra::DbResult<std::optional<infra::JobRecord>> JobExecutor::run_one(domain::UnixMs now) {
    if (stuck_) {  // pętla jest jedna: żadne zadanie teraz nie pracuje
        if (auto freed = store_->recover_running(now); !freed) {
            return std::unexpected(std::move(freed.error()));
        }
        stuck_ = false;
    }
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
        const auto t0 = std::chrono::steady_clock::now();
        step = run_handler(it->second, ctx);
        board_.end();
        log_step(job, step,
                 std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
                     .count());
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
        stuck_ = true;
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
