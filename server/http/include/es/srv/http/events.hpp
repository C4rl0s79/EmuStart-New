#pragma once

// Kanał zdarzeń (docs/api/events.md): kolejka ramek połączenia z regułami przepełnienia (§5) i hub, który
// rozsyła delty biblioteki wszystkim połączeniom (§4.3) i co sekundę sprawdza ich uprawnienia (§4.9, R3-07).
// Hub nigdy nie czeka na gniazdo: `EventSink::deliver` tylko wkłada ramkę do kolejki połączenia.

#include "es/api/events.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_store.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace es::srv::http {

struct QueuedFrame {
    api::EventType type = api::EventType::ping;
    std::shared_ptr<const std::string> data;  // `event_data`, współdzielone między połączeniami
};

// Kolejka wysyłki jednego połączenia (§5). Nie jest bezpieczna wątkowo: używa jej strand połączenia.
class FrameQueue {
public:
    enum class Push { queued, dropped, slow_consumer };

    explicit FrameQueue(std::size_t max_frames = 64, std::size_t max_bytes = std::size_t{512} << 10U)
        : max_frames_(max_frames), max_bytes_(max_bytes) {}

    // Do pierwszego `hello` inne ramki są odrzucane: zmiany sprzed `hello` obejmuje jego `server_rev`.
    void start_with_hello() noexcept { hello_first_ = true; }

    // `current_rev` trafia do podpowiedzi `queue_overflow`. Ramka zmian biblioteki przy oczekującej
    // podpowiedzi jest odrzucana (`dropped`), a podpowiedź dostaje bieżący `rev`. `slow_consumer` = zamknąć
    // 4009.
    [[nodiscard]] Push push(QueuedFrame frame, std::int64_t current_rev);
    // Ramka spoza limitów (np. `device.revoked` przed zamknięciem).
    void push_unbounded(QueuedFrame frame);
    [[nodiscard]] std::optional<QueuedFrame> pop();
    void clear() noexcept;

    [[nodiscard]] bool empty() const noexcept { return frames_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return frames_.size(); }
    [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }

private:
    [[nodiscard]] bool fits(const QueuedFrame& frame) const noexcept;
    void append(QueuedFrame frame);
    void set_hint(std::int64_t rev);

    std::size_t max_frames_;
    std::size_t max_bytes_;
    std::deque<QueuedFrame> frames_;
    std::size_t bytes_ = 0;
    bool hint_pending_ = false;
    bool hello_first_ = false;
};

// Połączenie widziane przez hub. Metody są bezpieczne wątkowo (przekazują pracę na strand połączenia).
class EventSink {
public:
    EventSink() = default;
    EventSink(const EventSink&) = delete;
    EventSink& operator=(const EventSink&) = delete;
    EventSink(EventSink&&) = delete;
    EventSink& operator=(EventSink&&) = delete;
    virtual ~EventSink() = default;

    virtual void deliver(QueuedFrame frame, std::int64_t current_rev) = 0;
    // `last` (opcjonalna) wychodzi przed zamknięciem, poza limitami kolejki; bez niej kolejka jest
    // czyszczona.
    virtual void close(std::uint16_t code, std::optional<QueuedFrame> last) = 0;
};

struct EventHubOptions {
    std::size_t max_per_device = 4;
    std::size_t max_total = 256;  // R3-19: 200 połączeń w budżecie pamięci (pomiar 4h-1, test [budget])
    std::size_t max_unauthenticated_per_addr = 16;
    std::chrono::milliseconds token_grace{60'000};
};

class EventHub {
public:
    EventHub(app::AuthService& auth, infra::LibraryStore& library, EventHubOptions options,
             std::function<app::UnixMs()> now);

    // Jedno połączenie SQLite: każdy dostęp do bazy (także dyspozytor HTTP) bierze ten muteks.
    [[nodiscard]] std::mutex& db_mutex() noexcept { return db_mu_; }

    [[nodiscard]] bool enter_unauthenticated(const std::string& addr);
    void leave_unauthenticated(const std::string& addr);

    // false = limit połączeń (na urządzenie albo łączny). Konto `admin` w strefie prywatnej dostaje też
    // `device.enroll_requested` (events.md §4).
    [[nodiscard]] bool join(const std::shared_ptr<EventSink>& sink, const app::Principal& who,
                            std::string token, api::NetworkZone zone = api::NetworkZone::private_);
    // Kanał panelu lokalnego (`/admin/events` po pipe): bez tokenu i bez limitów połączeń klientów; dostaje
    // `job.progress` i `device.enroll_requested`, nie dostaje biblioteki.
    void join_panel(const std::shared_ptr<EventSink>& sink);
    // Źródło postępu zadań dla panelu (nullptr = brak).
    void set_jobs(infra::JobStore* jobs) noexcept { jobs_ = jobs; }
    // Źródło `gog.auth_required` dla panelu (events.md §4.8): przy przejściu stanu i po połączeniu panelu.
    void set_gog(std::function<std::optional<api::GogAuthRequiredEvent>()> gog) { gog_ = std::move(gog); }
    // Odnowienie tokenu tego samego urządzenia (§2 pkt 5).
    void renew(const EventSink* sink, const app::Principal& who, std::string token);
    void leave(const EventSink* sink);

    // Największy `rev` dziennika (dla `hello`); przed pierwszym taktem ustawia też punkt startu delt.
    [[nodiscard]] std::int64_t server_rev();
    // Takt 250 ms: zmiany od ostatniej rozesłanej delty jako jedna delta albo `resync_hint` (§4.3), nowe
    // zgłoszenia urządzeń i postęp zadań dla panelu (≤ 1 Hz na zadanie, zmiana stanu od razu).
    void tick();
    // Co 1 s: unieważnione urządzenie → `device.revoked` + 4004; inne utraty uprawnień → 4001.
    void revalidate();

    [[nodiscard]] std::size_t connections() const;

private:
    struct Entry {
        std::weak_ptr<EventSink> sink;
        app::Id device_id = 0;
        std::string token;
        app::UnixMs token_expires_at = 0;
        bool admin = false;  // konto admin w strefie prywatnej
        bool panel = false;  // kanał panelu lokalnego
    };
    enum class Audience { clients, admins_and_panel, panel };
    struct SentJob {
        api::ServerJobState state = api::ServerJobState::queued;
        std::int64_t done = -1;
        app::UnixMs at = 0;
        std::string phase;
        app::UnixMs next = 0;
    };

    void library_tick();
    void enroll_tick();
    void jobs_tick();
    void gog_tick();
    void broadcast(const QueuedFrame& frame, std::int64_t rev, Audience audience = Audience::clients);

    app::AuthService* auth_;
    infra::LibraryStore* library_;
    EventHubOptions options_;
    std::function<app::UnixMs()> now_;
    std::mutex db_mu_;

    mutable std::mutex mu_;  // rejestr połączeń; nigdy trzymany razem z db_mu_ w odwrotnej kolejności
    std::map<const EventSink*, Entry> entries_;
    std::map<std::string, std::size_t> unauthenticated_;
    std::int64_t last_rev_ = -1;  // -1 = jeszcze nie odczytany
    app::UnixMs started_at_ = 0;
    std::int64_t last_enroll_id_ = -1;  // -1 = jeszcze nie odczytany
    infra::JobStore* jobs_ = nullptr;
    std::map<app::Id, SentJob> sent_jobs_;  // tylko wątek taktu
    std::function<std::optional<api::GogAuthRequiredEvent>()> gog_;
    std::optional<std::int64_t> gog_sent_since_;  // tylko wątek taktu
};

}  // namespace es::srv::http
