#pragma once

// Wykonawca zadań w tle (ADR 0016): rejestr obsługi według `ServerJobKind` i wykonanie jednej paczki pracy
// najbliższego zadania z `JobStore`. Pętla wątku, tryb tła Windows i harmonogram okresowy przychodzą przy
// spięciu `es-server`; `run_one` jest jedynym krokiem, który ta pętla wywołuje.

#include "es/api/enums.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/job_store.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::app {

enum class JobOutcome {
    done,   // zadanie skończone
    more,   // paczka zrobiona, jest dalej: wraca do kolejki od punktu kontrolnego
    retry,  // błąd przejściowy: ponowienie z opóźnieniem
    fatal,  // błąd trwały: `failed` od razu
};

struct JobStep {
    JobOutcome outcome = JobOutcome::done;
    std::string error;  // dla `retry` i `fatal`
};

// Widok zadania dla obsługi: punkty kontrolne i postęp bieżącego zadania.
class JobContext {
public:
    JobContext(infra::JobStore& store, const infra::JobRecord& job, domain::UnixMs now) noexcept
        : store_(&store), job_(&job), now_(now) {}

    [[nodiscard]] const infra::JobRecord& job() const noexcept { return *job_; }
    [[nodiscard]] domain::UnixMs now() const noexcept { return now_; }
    [[nodiscard]] infra::DbResult<std::optional<std::string>> checkpoint(std::string_view key) {
        return store_->checkpoint(job_->id, key);
    }
    [[nodiscard]] infra::DbResult<void> set_checkpoint(std::string_view key, std::string_view value) {
        return store_->set_checkpoint(job_->id, key, value);
    }
    [[nodiscard]] infra::DbResult<void> set_progress(std::int64_t done, std::int64_t total) {
        return store_->set_progress(job_->id, done, total, now_);
    }

private:
    infra::JobStore* store_;
    const infra::JobRecord* job_;
    domain::UnixMs now_;
};

using JobHandler = std::function<JobStep(JobContext&)>;

class JobExecutor {
public:
    explicit JobExecutor(infra::JobStore& store) noexcept : store_(&store) {}

    void on(api::ServerJobKind kind, JobHandler handler) { handlers_[kind] = std::move(handler); }

    // Jedna paczka najbliższego zadania. Zwraca zadanie po wykonaniu albo nullopt, gdy nic nie czeka. Wyjątek
    // obsługi = błąd przejściowy (zadanie nie ginie); brak obsługi rodzaju = błąd trwały.
    [[nodiscard]] infra::DbResult<std::optional<infra::JobRecord>> run_one(domain::UnixMs now);

private:
    infra::JobStore* store_;
    std::map<api::ServerJobKind, JobHandler> handlers_;
};

}  // namespace es::srv::app
