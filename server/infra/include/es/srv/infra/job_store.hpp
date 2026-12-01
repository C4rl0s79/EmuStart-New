#pragma once

// Trwała kolejka zadań serwera w tle: `jobs` i `job_checkpoints` (docs/db/server-schema.md, ADR 0016).
// Zadanie pracuje paczkami i zapisuje punkty kontrolne, więc restart serwera nic nie traci: przy starcie
// `running` wraca do `queued` i wznawia się od ostatniego punktu. Zmiany stanu po wykonaniu (`complete`,
// `requeue`, `fail`) działają tylko na zadaniu `running`: anulowane w trakcie paczki zostaje anulowane. Tylko
// zapytania z parametrami (R3-17).

#include "es/api/enums.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::srv::infra {

struct JobRecord {
    domain::Id id = 0;
    api::ServerJobKind kind = api::ServerJobKind::gc;
    std::string target;
    api::ServerJobState state = api::ServerJobState::queued;
    int priority = 0;  // większy = wcześniej
    int attempts = 0;  // nieudane próby od ostatniego sukcesu paczki
    domain::UnixMs next_run_at = 0;
    std::int64_t progress_done = 0;
    std::int64_t progress_total = 0;
    std::optional<std::string> error;

    friend bool operator==(const JobRecord&, const JobRecord&) = default;
};

class JobStore {
public:
    explicit JobStore(Database& db) noexcept : db_(&db) {}

    // Nowe zadanie `queued` do wykonania od `run_at`. Aktywne zadanie (`queued`, `running`, `paused`,
    // `retry_wait`) tego samego `kind` i `target` nie jest dublowane: zwracane jest jego `id`.
    [[nodiscard]] DbResult<domain::Id> enqueue(api::ServerJobKind kind, std::string_view target, int priority,
                                               domain::UnixMs run_at, domain::UnixMs now);
    // Najbliższe zadanie do wykonania (`queued` albo `retry_wait` z `next_run_at ≤ now`; najpierw priorytet,
    // potem termin) przechodzi w `running` w jednej transakcji. nullopt = nic do zrobienia.
    [[nodiscard]] DbResult<std::optional<JobRecord>> claim_due(domain::UnixMs now);
    [[nodiscard]] DbResult<std::optional<JobRecord>> find(domain::Id id);

    [[nodiscard]] DbResult<void> set_progress(domain::Id id, std::int64_t done, std::int64_t total,
                                              domain::UnixMs now);
    [[nodiscard]] DbResult<std::optional<std::string>> checkpoint(domain::Id id, std::string_view key);
    [[nodiscard]] DbResult<void> set_checkpoint(domain::Id id, std::string_view key, std::string_view value);

    // `running` → `completed`; punkty kontrolne są usuwane. false = zadanie nie było `running`.
    [[nodiscard]] DbResult<bool> complete(domain::Id id, domain::UnixMs now);
    // `running` → `queued` od razu („jest dalej”); licznik prób wraca do zera.
    [[nodiscard]] DbResult<bool> requeue(domain::Id id, domain::UnixMs now);
    // `running` → `retry_wait` z `next_run_at = now + job_retry_delay_ms(attempts)` albo `failed`, gdy
    // `permanent` lub po `kJobMaxAttempts` próbach. Punkty kontrolne zostają (ponowienie wznawia od nich).
    [[nodiscard]] DbResult<bool> fail(domain::Id id, std::string_view error, bool permanent,
                                      domain::UnixMs now);
    // Aktywne zadanie → `cancelled`; punkty kontrolne są usuwane. false = zadanie nie było aktywne.
    [[nodiscard]] DbResult<bool> cancel(domain::Id id, domain::UnixMs now);
    // Czas ostatniego zakończenia (`completed`, `failed`, `cancelled`) zadania `kind` + `target`; nullopt =
    // nigdy. Podstawa terminów `Scheduler`.
    [[nodiscard]] DbResult<std::optional<domain::UnixMs>> last_finished(api::ServerJobKind kind,
                                                                        std::string_view target);
    // Czy trwa (`queued`, `running`, `paused`, `retry_wait`) zadanie któregoś z rodzajów `kinds`.
    [[nodiscard]] DbResult<bool> any_active(std::span<const api::ServerJobKind> kinds);
    // Przy starcie serwera: każde `running` (przerwane awarią) → `queued`. Zwraca liczbę zadań.
    [[nodiscard]] DbResult<int> recover_running(domain::UnixMs now);

private:
    Database* db_;
};

}  // namespace es::srv::infra
