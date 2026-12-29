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
#include <vector>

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
    std::string progress_phase;  // faza zadania wieloetapowego (patrz `api::valid_job_phase`); puste = brak
    std::optional<std::string> error;
    domain::UnixMs created_at = 0;
    domain::UnixMs updated_at = 0;

    friend bool operator==(const JobRecord&, const JobRecord&) = default;
};

class JobStore {
public:
    explicit JobStore(Database& db) noexcept : db_(&db) {}

    // Nowe zadanie `queued` do wykonania od `run_at`. Aktywne zadanie (`queued`, `running`, `paused`,
    // `retry_wait`) tego samego `kind` i `target` nie jest dublowane: zwracane jest jego `id`.
    // `created` (opcjonalnie): true = nowe zadanie, false = zwrócono istniejące.
    [[nodiscard]] DbResult<domain::Id> enqueue(api::ServerJobKind kind, std::string_view target, int priority,
                                               domain::UnixMs run_at, domain::UnixMs now,
                                               bool* created = nullptr);
    // Najbliższe zadanie do wykonania (`queued` albo `retry_wait` z `next_run_at ≤ now`; najpierw priorytet,
    // potem termin) przechodzi w `running` w jednej transakcji. nullopt = nic do zrobienia.
    [[nodiscard]] DbResult<std::optional<JobRecord>> claim_due(domain::UnixMs now);
    [[nodiscard]] DbResult<std::optional<JobRecord>> find(domain::Id id);
    // Aktywne zadanie (`queued`, `running`, `paused`, `retry_wait`) danego rodzaju i celu.
    [[nodiscard]] DbResult<std::optional<JobRecord>> active(api::ServerJobKind kind, std::string_view target);
    // Ręczne zlecenie: zadanie `queued`/`retry_wait` zaplanowane na później przesunięte na `now`; inne stany
    // bez zmian.
    [[nodiscard]] DbResult<bool> run_now(domain::Id id, domain::UnixMs now);
    // Ręczne „uruchom teraz”: jak `run_now`, a wstrzymane wznawia.
    [[nodiscard]] DbResult<bool> start(domain::Id id, domain::UnixMs now);
    // Raise an active job priority without lowering an already explicit request.
    [[nodiscard]] DbResult<void> raise_priority(domain::Id id, int priority);
    // Zbiorcze zakolejkowanie listy celów w jednej transakcji (deduplikacja + raise_priority + run_now).
    [[nodiscard]] DbResult<std::vector<domain::Id>> enqueue_batch(api::ServerJobKind kind,
                                                                  std::span<const std::string> targets,
                                                                  int priority, domain::UnixMs run_at,
                                                                  domain::UnixMs now);

    // Postęp `done`/`total` w jednostce rodzaju (events.md §4.7) i faza (puste = brak).
    [[nodiscard]] DbResult<void> set_progress(domain::Id id, std::int64_t done, std::int64_t total,
                                              std::string_view phase, domain::UnixMs now);
    [[nodiscard]] DbResult<std::optional<std::string>> checkpoint(domain::Id id, std::string_view key);
    [[nodiscard]] DbResult<void> set_checkpoint(domain::Id id, std::string_view key, std::string_view value);

    // `running` → `completed`; punkty kontrolne są usuwane. false = zadanie nie było `running`.
    [[nodiscard]] DbResult<bool> complete(domain::Id id, domain::UnixMs now);
    // `running` → `queued` („jest dalej”) z terminem `run_at` (0 = od razu); licznik prób wraca do zera.
    // Następna paczka: `run_at` > `now` przesuwa termin; bez opóźnienia zadanie zachowuje miejsce w kolejce
    // (rozpoczęte pobieranie gry trwa do końca, następne czekają — wymaganie użytkownika 2026-12-14).
    [[nodiscard]] DbResult<bool> requeue(domain::Id id, domain::UnixMs now, domain::UnixMs run_at = 0);
    // `running` → `retry_wait` z `next_run_at = now + job_retry_delay_ms(attempts)` albo `failed`, gdy
    // `permanent` lub po `kJobMaxAttempts` próbach. Punkty kontrolne zostają (ponowienie wznawia od nich).
    [[nodiscard]] DbResult<bool> fail(domain::Id id, std::string_view error, bool permanent,
                                      domain::UnixMs now);
    // Aktywne zadanie → `cancelled`; punkty kontrolne są usuwane. false = zadanie nie było aktywne.
    [[nodiscard]] DbResult<bool> cancel(domain::Id id, domain::UnixMs now);
    // Każde aktywne zadanie rodzaju `kind` → `cancelled` (np. zadania GOG po odłączeniu konta). Zwraca
    // liczbę.
    [[nodiscard]] DbResult<int> cancel_kind(api::ServerJobKind kind, domain::UnixMs now);
    // Anuluje wszystkie oczekujące (`queued`, `retry_wait`, `paused`) opcjonalnie dla `kind` (bez `running`).
    [[nodiscard]] DbResult<int> cancel_queued(domain::UnixMs now,
                                              std::optional<api::ServerJobKind> kind = std::nullopt);
    // Usuwa zakończone/anulowane/błędne wpisy historii z `jobs` (opcjonalnie tylko dla `kind`); ostatni
    // zakończony wpis każdego rodzaju bez celu zostaje (`last_finished`: termin zadań okresowych).
    [[nodiscard]] DbResult<int> purge_finished(std::optional<api::ServerJobKind> kind = std::nullopt);
    // Czas ostatniego zakończenia (`completed`, `failed`, `cancelled`) zadania `kind` + `target`; nullopt =
    // nigdy. Podstawa terminów `Scheduler`.
    [[nodiscard]] DbResult<std::optional<domain::UnixMs>> last_finished(api::ServerJobKind kind,
                                                                        std::string_view target);
    // Panel lokalny: najnowsze najpierw, filtr stanu i rodzaju.
    // shortcut: najwyżej `limit` pozycji bez kursora; kursor, gdy pomiar pokaże potrzebę.
    [[nodiscard]] DbResult<std::vector<JobRecord>> list(std::optional<api::ServerJobState> state,
                                                        std::optional<api::ServerJobKind> kind,
                                                        std::size_t limit);
    // `queued`/`running`/`retry_wait` → `paused`. false = inny stan.
    [[nodiscard]] DbResult<bool> pause(domain::Id id, domain::UnixMs now);
    // `paused` → `queued` od razu.
    [[nodiscard]] DbResult<bool> resume(domain::Id id, domain::UnixMs now);
    // `failed` → `queued` od razu, próby od zera (punkty kontrolne zostają).
    [[nodiscard]] DbResult<bool> retry(domain::Id id, domain::UnixMs now);
    // Czy trwa (`queued`, `running`, `paused`, `retry_wait`) zadanie któregoś z rodzajów `kinds`.
    // Zadanie trwa, ma ruszyć teraz albo już zaczęło i czeka (także wstrzymane). Samo zaplanowane na później
    // nie.
    [[nodiscard]] DbResult<bool> any_started(std::span<const api::ServerJobKind> kinds, domain::UnixMs now);
    // Przy starcie serwera: każde `running` (przerwane awarią) → `queued`. Zwraca liczbę zadań.
    [[nodiscard]] DbResult<int> recover_running(domain::UnixMs now);

private:
    Database* db_;
};

}  // namespace es::srv::infra
