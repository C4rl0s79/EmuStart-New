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
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::app {

enum class JobOutcome {
    done,   // zadanie skończone
    more,   // paczka zrobiona, jest dalej: wraca do kolejki od punktu kontrolnego
    retry,  // błąd przejściowy: ponowienie z opóźnieniem
    fatal,  // błąd trwały: `failed` od razu
};

struct JobStep {
    JobOutcome outcome = JobOutcome::done;
    std::string error;            // dla `retry` i `fatal`
    domain::UnixMs delay_ms = 0;  // dla `more`: następna paczka najwcześniej po tym czasie (bramka dysku)
};

// Co wykonawca robi teraz (okno serwera, 5d-4): rodzaj, cel, faza i postęp bieżącego kroku zadania. Czytane
// z innego wątku niż pętla zadań.
struct JobActivity {
    api::ServerJobKind kind = api::ServerJobKind::gc;
    std::string target;
    std::string phase;
    std::int64_t done = 0;
    std::int64_t total = 0;
};

class ActivityBoard {
public:
    // Postęp z poprzedniej paczki zadania (z `jobs`), żeby linia stanu nie gubiła fazy do pierwszego
    // `set_progress` kolejnej paczki.
    void begin(api::ServerJobKind kind, std::string target, std::string phase = {}, std::int64_t done = 0,
               std::int64_t total = 0) {
        const std::lock_guard lock(mu_);
        now_ = JobActivity{kind, std::move(target), std::move(phase), done, total};
    }
    void progress(std::string_view phase, std::int64_t done, std::int64_t total) {
        const std::lock_guard lock(mu_);
        if (now_) {
            now_->phase = phase;
            now_->done = done;
            now_->total = total;
        }
    }
    void end() {
        const std::lock_guard lock(mu_);
        now_.reset();
    }
    [[nodiscard]] std::optional<JobActivity> current() const {
        const std::lock_guard lock(mu_);
        return now_;
    }

private:
    mutable std::mutex mu_;
    std::optional<JobActivity> now_;
};

// Widok zadania dla obsługi: punkty kontrolne i postęp bieżącego zadania.
class JobContext {
public:
    JobContext(infra::JobStore& store, const infra::JobRecord& job, domain::UnixMs now,
               ActivityBoard* board = nullptr) noexcept
        : store_(&store), job_(&job), now_(now), board_(board) {}

    [[nodiscard]] const infra::JobRecord& job() const noexcept { return *job_; }
    [[nodiscard]] domain::UnixMs now() const noexcept { return now_; }
    [[nodiscard]] infra::DbResult<std::optional<std::string>> checkpoint(std::string_view key) {
        return store_->checkpoint(job_->id, key);
    }
    [[nodiscard]] infra::DbResult<void> set_checkpoint(std::string_view key, std::string_view value) {
        return store_->set_checkpoint(job_->id, key, value);
    }
    // Pozycje listy zrobione w tym zadaniu, po nazwie: lista może się zmienić między krokami, więc numer
    // pozycji wskazałby inną. Nazwy bez znaku nowej linii.
    [[nodiscard]] infra::DbResult<std::set<std::string, std::less<>>> done_items();
    [[nodiscard]] infra::DbResult<void> set_done_items(const std::set<std::string, std::less<>>& items);
    // Czy bieżące zadanie nadal ma w bazie stan `running` (nie zostało anulowane ani usunięte w tle).
    [[nodiscard]] infra::DbResult<bool> running() const {
        auto j = store_->find(job_->id);
        if (!j) {
            return std::unexpected(std::move(j.error()));
        }
        return *j && (*j)->state == api::ServerJobState::running;
    }
    // Każde zadanie zgłasza postęp w jednostce rodzaju (events.md §4.7) i fazę, gdy ma kilka etapów
    // (SPECIFICATION: co robi, postęp, kiedy skończy). `total` = 0 tylko, gdy nieznany.
    [[nodiscard]] infra::DbResult<void> set_progress(std::int64_t done, std::int64_t total,
                                                     std::string_view phase = {}) {
        if (board_ != nullptr) {
            board_->progress(phase, done, total);
        }
        return store_->set_progress(job_->id, done, total, phase, now_);
    }

private:
    infra::JobStore* store_;
    const infra::JobRecord* job_;
    domain::UnixMs now_;
    ActivityBoard* board_;
};

using JobHandler = std::function<JobStep(JobContext&)>;

class JobExecutor {
public:
    explicit JobExecutor(infra::JobStore& store) noexcept : store_(&store) {}

    void on(api::ServerJobKind kind, JobHandler handler) { handlers_[kind] = std::move(handler); }

    // Jedna paczka najbliższego zadania. Zwraca zadanie po wykonaniu albo nullopt, gdy nic nie czeka. Wyjątek
    // obsługi = błąd przejściowy (zadanie nie ginie); brak obsługi rodzaju = błąd trwały.
    [[nodiscard]] infra::DbResult<std::optional<infra::JobRecord>> run_one(domain::UnixMs now);
    // Bieżący krok zadania (nullopt = nic się nie wykonuje).
    [[nodiscard]] std::optional<JobActivity> activity() const { return board_.current(); }

private:
    infra::JobStore* store_;
    ActivityBoard board_;
    std::map<api::ServerJobKind, JobHandler> handlers_;
    bool stuck_ = false;  // wynik kroku się nie zapisał: zadanie zostało w `running`
};

// Zadanie okresowe (np. `gc` raz na dobę).
struct ScheduleEntry {
    api::ServerJobKind kind = api::ServerJobKind::gc;
    std::string target;
    domain::UnixMs interval_ms = 0;
    int priority = 0;
};

// Harmonogram zadań okresowych (ARCHITECTURE §5): jeden zegar, terminy wynikają z `jobs` (ostatnie
// zakończenie), więc restart niczego nie gubi. `tick` dodaje do kolejki każde zadanie okresowe z terminem
// `periodic_run_at`; aktywne zadanie nie jest dublowane (`JobStore::enqueue`), więc `tick` można wołać
// dowolnie często.
class Scheduler {
public:
    Scheduler(infra::JobStore& store, std::vector<ScheduleEntry> entries, std::uint64_t seed)
        : store_(&store), entries_(std::move(entries)), rng_(seed) {}

    [[nodiscard]] infra::DbResult<void> tick(domain::UnixMs now);

private:
    infra::JobStore* store_;
    std::vector<ScheduleEntry> entries_;
    std::mt19937_64 rng_;
};

}  // namespace es::srv::app
