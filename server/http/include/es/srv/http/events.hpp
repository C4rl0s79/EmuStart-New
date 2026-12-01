#pragma once

// Kanał zdarzeń (docs/api/events.md): kolejka ramek połączenia z regułami przepełnienia (§5) i hub, który
// rozsyła delty biblioteki wszystkim połączeniom (§4.3) i co sekundę sprawdza ich uprawnienia (§4.9, R3-07).
// Hub nigdy nie czeka na gniazdo: `EventSink::deliver` tylko wkłada ramkę do kolejki połączenia.

#include "es/api/events.hpp"
#include "es/srv/app/auth.hpp"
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
    std::size_t max_total = 128;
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

    // false = limit połączeń (na urządzenie albo łączny).
    [[nodiscard]] bool join(const std::shared_ptr<EventSink>& sink, const app::Principal& who,
                            std::string token);
    // Odnowienie tokenu tego samego urządzenia (§2 pkt 5).
    void renew(const EventSink* sink, const app::Principal& who, std::string token);
    void leave(const EventSink* sink);

    // Największy `rev` dziennika (dla `hello`); przed pierwszym taktem ustawia też punkt startu delt.
    [[nodiscard]] std::int64_t server_rev();
    // Takt 250 ms: zmiany od ostatniej rozesłanej delty jako jedna delta albo `resync_hint` (§4.3).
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
    };

    void broadcast(const QueuedFrame& frame, std::int64_t rev);

    app::AuthService* auth_;
    infra::LibraryStore* library_;
    EventHubOptions options_;
    std::function<app::UnixMs()> now_;
    std::mutex db_mu_;

    mutable std::mutex mu_;  // rejestr połączeń; nigdy trzymany razem z db_mu_ w odwrotnej kolejności
    std::map<const EventSink*, Entry> entries_;
    std::map<std::string, std::size_t> unauthenticated_;
    std::int64_t last_rev_ = -1;  // -1 = jeszcze nie odczytany
};

}  // namespace es::srv::http
