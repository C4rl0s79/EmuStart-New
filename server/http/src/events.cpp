#include "es/srv/http/events.hpp"

#include "es/api/errors.hpp"
#include "es/srv/domain/library.hpp"

#include <algorithm>
#include <utility>

namespace es::srv::http {

namespace {

bool is_library_frame(api::EventType type) noexcept {
    return type == api::EventType::library_delta || type == api::EventType::library_resync_hint ||
           type == api::EventType::game_changed || type == api::EventType::media_changed;
}

// Analizator clang zgłasza tu fałszywy wyciek w `make_shared` z STL MSVC (blok kontrolny `_Rep`).
QueuedFrame make_frame(const api::EventData& data) {
    return QueuedFrame{api::type_of(data), std::make_shared<const std::string>(api::event_data(data))};
}

}  // namespace

// ---------------------------------------------------------------------------------------------- FrameQueue
bool FrameQueue::fits(const QueuedFrame& frame) const noexcept {
    return frames_.size() < max_frames_ && bytes_ + frame.data->size() <= max_bytes_;
}

void FrameQueue::append(QueuedFrame frame) {
    bytes_ += frame.data->size();
    frames_.push_back(std::move(frame));
}

void FrameQueue::set_hint(std::int64_t rev) {
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): fałszywy alarm, zob. make_frame
    QueuedFrame hint = make_frame(api::ResyncHintEvent{rev, api::ResyncReason::queue_overflow});
    if (hint_pending_) {
        // Oczekująca podpowiedź zawsze niesie bieżący `rev`.
        for (QueuedFrame& f : frames_) {
            if (f.type == api::EventType::library_resync_hint) {
                bytes_ = bytes_ - f.data->size() + hint.data->size();
                f = std::move(hint);
                return;
            }
        }
    }
    append(std::move(hint));
    hint_pending_ = true;
}

FrameQueue::Push FrameQueue::push(QueuedFrame frame, std::int64_t current_rev) {
    if (hint_pending_ && is_library_frame(frame.type)) {
        set_hint(current_rev);
        return Push::dropped;
    }
    if (fits(frame)) {
        append(std::move(frame));
        return Push::queued;
    }
    // Krok 1: zmiany biblioteki zastępuje jedna podpowiedź `queue_overflow`.
    std::erase_if(frames_, [this](const QueuedFrame& f) {
        if (is_library_frame(f.type)) {
            bytes_ -= f.data->size();
            return true;
        }
        return false;
    });
    hint_pending_ = false;
    set_hint(current_rev);
    // Krok 2: kolejka nadal pełna (np. same ramki spoza biblioteki) → wolny odbiorca.
    if (frames_.size() > max_frames_ || bytes_ > max_bytes_) {
        return Push::slow_consumer;
    }
    if (is_library_frame(frame.type)) {
        return Push::dropped;
    }
    if (!fits(frame)) {
        return Push::slow_consumer;
    }
    append(std::move(frame));
    return Push::queued;
}

void FrameQueue::push_unbounded(QueuedFrame frame) {
    append(std::move(frame));
}

std::optional<QueuedFrame> FrameQueue::pop() {
    if (frames_.empty()) {
        return std::nullopt;
    }
    QueuedFrame f = std::move(frames_.front());
    frames_.pop_front();
    bytes_ -= f.data->size();
    if (f.type == api::EventType::library_resync_hint) {
        hint_pending_ = false;
    }
    return f;
}

void FrameQueue::clear() noexcept {
    frames_.clear();
    bytes_ = 0;
    hint_pending_ = false;
}

// ------------------------------------------------------------------------------------------------ EventHub
EventHub::EventHub(app::AuthService& auth, infra::LibraryStore& library, EventHubOptions options,
                   std::function<app::UnixMs()> now)
    : auth_(&auth), library_(&library), options_(options), now_(std::move(now)) {}

bool EventHub::enter_unauthenticated(const std::string& addr) {
    const std::lock_guard lock(mu_);
    std::size_t& n = unauthenticated_[addr];
    if (n >= options_.max_unauthenticated_per_addr) {
        return false;
    }
    ++n;
    return true;
}

void EventHub::leave_unauthenticated(const std::string& addr) {
    const std::lock_guard lock(mu_);
    const auto it = unauthenticated_.find(addr);
    if (it != unauthenticated_.end() && --it->second == 0) {
        unauthenticated_.erase(it);
    }
}

bool EventHub::join(const std::shared_ptr<EventSink>& sink, const app::Principal& who, std::string token) {
    const std::lock_guard lock(mu_);
    if (entries_.size() >= options_.max_total) {
        return false;
    }
    const auto same_device =
        std::ranges::count_if(entries_, [&](const auto& kv) { return kv.second.device_id == who.device.id; });
    if (static_cast<std::size_t>(same_device) >= options_.max_per_device) {
        return false;
    }
    entries_[sink.get()] = Entry{sink, who.device.id, std::move(token), who.token_expires_at};
    return true;
}

void EventHub::renew(const EventSink* sink, const app::Principal& who, std::string token) {
    const std::lock_guard lock(mu_);
    const auto it = entries_.find(sink);
    if (it != entries_.end()) {
        it->second.token = std::move(token);
        it->second.token_expires_at = who.token_expires_at;
    }
}

void EventHub::leave(const EventSink* sink) {
    const std::lock_guard lock(mu_);
    entries_.erase(sink);
}

std::size_t EventHub::connections() const {
    const std::lock_guard lock(mu_);
    return entries_.size();
}

std::int64_t EventHub::server_rev() {
    const std::lock_guard lock(db_mu_);
    const std::int64_t rev = library_->server_rev().value_or(0);
    // `hello` przed pierwszym taktem: zmiany po tym `rev` muszą pójść deltą, a nie zniknąć w starcie huba
    // (pierwszy takt tylko zapamiętuje `rev`). Kolejność blokad jak w `tick`: db_mu_, potem mu_.
    const std::lock_guard reg(mu_);
    if (last_rev_ < 0) {
        last_rev_ = rev;
    }
    return rev;
}

void EventHub::broadcast(const QueuedFrame& frame, std::int64_t rev) {
    std::vector<std::shared_ptr<EventSink>> sinks;
    {
        const std::lock_guard lock(mu_);
        sinks.reserve(entries_.size());
        for (const auto& [key, e] : entries_) {
            if (auto s = e.sink.lock()) {
                sinks.push_back(std::move(s));
            }
        }
    }
    for (const auto& s : sinks) {
        s->deliver(frame, rev);
    }
}

void EventHub::tick() {
    std::int64_t from = 0;
    {
        const std::lock_guard lock(mu_);
        from = last_rev_;
    }
    std::vector<infra::ChangeRow> rows;
    std::int64_t current = 0;
    {
        const std::lock_guard lock(db_mu_);
        const auto srv = library_->server_rev();
        if (!srv) {
            return;
        }
        current = *srv;
        if (from < 0 || current <= from) {
            if (from < 0) {
                const std::lock_guard reg(mu_);
                last_rev_ = current;
            }
            return;
        }
        auto changes = library_->changes_since(from, api::kMaxDeltaDeletes + 1);
        if (!changes) {
            return;
        }
        rows = std::move(*changes);
    }
    if (rows.empty()) {
        return;
    }

    std::optional<QueuedFrame> frame;
    std::int64_t rev = current;
    if (rows.size() <= api::kMaxDeltaDeletes) {
        rev = rows.back().rev;
        api::LibraryDeltaEvent delta;
        delta.from_rev = from;
        delta.rev = rev;
        for (const infra::ChangeRow& c : rows) {
            if (c.game) {
                delta.upserts.push_back(domain::to_item(*c.game));
            } else {
                delta.deletes.push_back(c.id);
            }
        }
        if (delta.upserts.size() <= api::kMaxDeltaUpserts) {
            // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): fałszywy alarm, zob. make_frame
            QueuedFrame f = make_frame(delta);
            if (f.data->size() <= api::kMaxDeltaData) {
                frame = std::move(f);
            }
        }
    }
    if (!frame) {
        frame = make_frame(api::ResyncHintEvent{rev, api::ResyncReason::delta_too_large});
    }
    {
        const std::lock_guard lock(mu_);
        last_rev_ = rev;
    }
    broadcast(*frame, rev);
}

void EventHub::revalidate() {
    struct Check {
        std::shared_ptr<EventSink> sink;
        Entry entry;
    };
    std::vector<Check> checks;
    {
        const std::lock_guard lock(mu_);
        checks.reserve(entries_.size());
        for (const auto& [key, e] : entries_) {
            if (auto s = e.sink.lock()) {
                checks.push_back(Check{std::move(s), e});
            }
        }
    }
    for (const Check& c : checks) {
        std::optional<std::uint16_t> close_code;
        bool revoked = false;
        {
            const std::lock_guard lock(db_mu_);
            if (auth_->authenticate(c.entry.token)) {
                continue;
            }
            const auto access = auth_->device_access(c.entry.device_id);
            if (!access) {
                continue;  // błąd bazy: sprawdzenie w następnym takcie
            }
            if (*access == app::DeviceAccess::revoked) {
                revoked = true;
                close_code = api::ws_close::device_revoked;
            } else if (*access == app::DeviceAccess::denied) {
                close_code = api::ws_close::unauthorized;
            } else {
                // Urządzenie w porządku, token nie: wygasły (okres łaski 60 s na odnowienie) albo wylogowany.
                const app::UnixMs now = now_();
                const bool expired = now >= c.entry.token_expires_at;
                if (!expired || now >= c.entry.token_expires_at + options_.token_grace.count()) {
                    close_code = api::ws_close::unauthorized;
                }
            }
        }
        if (!close_code) {
            continue;
        }
        leave(c.sink.get());
        c.sink->close(*close_code, revoked ? std::optional<QueuedFrame>(
                                                 make_frame(api::DeviceRevokedEvent{c.entry.device_id}))
                                           : std::nullopt);
    }
}

}  // namespace es::srv::http
