#pragma once

// Synchronizacja biblioteki klienta (ARCHITECTURE §6.1, docs/api/events.md §4): migawka `GET /library` po
// kursorze, potem delty od `meta.library_rev`; `reset = true` → migawka od zera. `rev` zapisywany dopiero z
// ostatnią stroną, więc przerwany sync zaczyna od początku. Zdarzenia WebSocket tylko wyzwalają te same
// kroki.

#include "es/api/events.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/net/events_client.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>

namespace es::cli::app {

class LibrarySync {
public:
    // `before_full`: przed zastąpieniem lokalnych danych całością z serwera; błąd wstrzymuje zastąpienie.
    LibrarySync(Session& session, infra::LibraryCache& cache,
                std::function<ClientResult<void>()> before_full = {}) noexcept
        : session_(&session), cache_(&cache), before_full_(std::move(before_full)) {}

    // Delta od lokalnego `rev` (albo migawka, gdy go nie ma). Wynik: `rev` po synchronizacji.
    [[nodiscard]] ClientResult<std::int64_t> sync();
    // `hello`: inny `server_id` albo `server_rev` mniejszy od lokalnego → migawka; większy → delta.
    [[nodiscard]] ClientResult<std::int64_t> on_hello(const api::HelloEvent& hello);
    // `library.delta` ciągła z lokalnym `rev` → zapis wprost; luka → `sync()`.
    [[nodiscard]] ClientResult<std::int64_t> on_delta(const api::LibraryDeltaEvent& delta);

private:
    [[nodiscard]] ClientResult<std::int64_t> run(std::optional<std::int64_t> since);
    // Lista dołączonych wydań dla biblioteki o tym `rev`; nieudane pobranie ponawia następna synchronizacja.
    void refresh_releases(std::int64_t rev);

    Session* session_;
    infra::LibraryCache* cache_;
    std::function<ClientResult<void>()> before_full_;
};

enum class EventsState { running, revoked };

// Jedna ramka kanału zdarzeń: `ping` → `pong`, `hello`/`library.*` → `LibrarySync`, `device.revoked` →
// `revoked`. Brak ramki w `timeout` to nie błąd.
[[nodiscard]] ClientResult<EventsState> pump_event(net::EventsClient& events, LibrarySync& sync,
                                                   std::chrono::milliseconds timeout);

}  // namespace es::cli::app
