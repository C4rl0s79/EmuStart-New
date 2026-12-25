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
    if (hello_first_ && frame.type != api::EventType::hello) {
        return Push::dropped;
    }
    hello_first_ = false;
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
    : auth_(&auth), library_(&library), options_(options), now_(std::move(now)), started_at_(now_()) {}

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

bool EventHub::join(const std::shared_ptr<EventSink>& sink, const app::Principal& who, std::string token,
                    api::NetworkZone zone) {
    const std::lock_guard lock(mu_);
    if (entries_.size() >= options_.max_total) {
        return false;
    }
    const auto same_device =
        std::ranges::count_if(entries_, [&](const auto& kv) { return kv.second.device_id == who.device.id; });
    if (static_cast<std::size_t>(same_device) >= options_.max_per_device) {
        return false;
    }
    const bool admin = who.user.is_admin() && zone == api::NetworkZone::private_;
    entries_[sink.get()] = Entry{sink, who.device.id, std::move(token), who.token_expires_at, admin, false};
    return true;
}

void EventHub::join_panel(const std::shared_ptr<EventSink>& sink) {
    {
        const std::lock_guard lock(mu_);
        entries_[sink.get()] = Entry{sink, 0, {}, 0, false, true};
    }
    if (gog_) {
        if (auto ev = gog_()) {
            // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): fałszywy alarm, zob. make_frame
            sink->deliver(make_frame(*ev), 0);  // stan trwa: nowy panel dostaje go od razu
        }
    }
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

void EventHub::broadcast(const QueuedFrame& frame, std::int64_t rev, Audience audience) {
    std::vector<std::shared_ptr<EventSink>> sinks;
    {
        const std::lock_guard lock(mu_);
        sinks.reserve(entries_.size());
        for (const auto& [key, e] : entries_) {
            const bool wanted = audience == Audience::clients            ? !e.panel
                                : audience == Audience::admins_and_panel ? e.panel || e.admin
                                                                         : e.panel;
            if (!wanted) {
                continue;
            }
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
    library_tick();
    enroll_tick();
    jobs_tick();
    gog_tick();
}

void EventHub::gog_tick() {
    if (!gog_) {
        return;
    }
    const auto ev = gog_();
    if (!ev) {
        gog_sent_since_.reset();
        return;
    }
    if (gog_sent_since_ != ev->since) {
        gog_sent_since_ = ev->since;
        broadcast(make_frame(*ev), 0, Audience::panel);
    }
}

void EventHub::enroll_tick() {
    std::vector<api::EnrollRequestInfo> fresh;
    {
        const std::lock_guard lock(db_mu_);
        const auto pending = auth_->list_pending();
        if (!pending) {
            return;
        }
        std::int64_t top = last_enroll_id_;
        for (const api::EnrollRequestInfo& r : *pending) {
            // Pierwszy takt: tylko zgłoszenia z czasu działania hubu (starsze panel zobaczy na liście).
            const bool fresh_one =
                last_enroll_id_ >= 0 ? r.id > last_enroll_id_ : r.created_at >= started_at_;
            if (fresh_one) {
                fresh.push_back(r);
            }
            top = std::max(top, r.id);
        }
        last_enroll_id_ = std::max<std::int64_t>(top, 0);
    }
    for (const api::EnrollRequestInfo& r : fresh) {
        broadcast(make_frame(api::EnrollRequestedEvent{r.id, r.login, r.device_name, r.expires_at}), 0,
                  Audience::admins_and_panel);
    }
}

void EventHub::jobs_tick() {
    if (jobs_ == nullptr) {
        return;
    }
    {
        const std::lock_guard lock(mu_);
        if (std::ranges::none_of(entries_, [](const auto& kv) { return kv.second.panel; })) {
            sent_jobs_.clear();
            return;
        }
    }
    constexpr app::UnixMs kMinInterval = 1000;  // ≤ 1 Hz na zadanie (events.md §4.7)
    const app::UnixMs now = now_();
    std::vector<infra::JobRecord> jobs;
    {
        const std::lock_guard lock(db_mu_);
        for (const auto state : {api::ServerJobState::queued, api::ServerJobState::running,
                                 api::ServerJobState::paused, api::ServerJobState::retry_wait}) {
            if (auto list = jobs_->list(state, std::nullopt, 32); list) {
                jobs.insert(jobs.end(), list->begin(), list->end());
            }
        }
        // Zadania śledzone, które zniknęły z aktywnych: stan końcowy wychodzi zawsze, raz;
        // usunięte przez `purge_finished` przestają być śledzone.
        std::vector<domain::Id> missing;
        for (const auto& [id, sent] : sent_jobs_) {
            const bool active =
                std::ranges::any_of(jobs, [id](const infra::JobRecord& j) { return j.id == id; });
            if (!active) {
                if (auto j = jobs_->find(id); j && *j) {
                    jobs.push_back(**j);
                } else if (j && !*j) {
                    missing.push_back(id);
                }
            }
        }
        for (const domain::Id id : missing) {
            sent_jobs_.erase(id);
        }
    }
    for (const infra::JobRecord& j : jobs) {
        SentJob& sent = sent_jobs_[j.id];
        const bool state_changed = sent.done < 0 || sent.state != j.state || sent.phase != j.progress_phase ||
                                   (j.state == api::ServerJobState::queued && sent.next != j.next_run_at);
        const bool progressed = j.progress_done != sent.done && now - sent.at >= kMinInterval;
        if (!state_changed && !progressed) {
            continue;
        }
        sent = SentJob{j.state, j.progress_done, now, j.progress_phase, j.next_run_at};
        broadcast(make_frame(api::JobProgressEvent{
                      j.id, j.kind, j.state, j.progress_done, j.progress_total,
                      j.progress_phase.empty() ? std::nullopt : std::optional<std::string>(j.progress_phase),
                      j.target.empty() ? std::nullopt : std::optional<std::string>(j.target), j.next_run_at}),
                  0, Audience::panel);
    }
    std::erase_if(sent_jobs_, [](const auto& kv) {
        const auto st = kv.second.state;
        return st == api::ServerJobState::completed || st == api::ServerJobState::failed ||
               st == api::ServerJobState::cancelled;
    });
}

void EventHub::library_tick() {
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
            if (c.key.empty()) {
                continue;  // gra bez numeru platformy nie istnieje dla klientów (5c-29)
            }
            if (c.game) {
                delta.upserts.push_back(domain::to_item(*c.game));
            } else {
                delta.deletes.push_back(c.key);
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
            if (e.panel) {
                continue;  // panel: kontrola wywołującego przy połączeniu pipe (ADR 0019), bez tokenu
            }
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
