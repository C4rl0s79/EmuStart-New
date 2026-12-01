#include "es/srv/domain/jobs.hpp"

#include <algorithm>

namespace es::srv::domain {

UnixMs job_retry_delay_ms(int attempts) noexcept {
    constexpr UnixMs kBase = 30'000;
    constexpr UnixMs kMax = 6LL * 60 * 60 * 1000;
    const int shift = std::clamp(attempts - 1, 0, 20);  // 30 s · 2^20 i tak przekracza 6 h
    return std::min(kBase << shift, kMax);
}

UnixMs periodic_run_at(std::optional<UnixMs> last_finished, UnixMs interval_ms, UnixMs now, double u,
                       UnixMs startup_spread_ms) noexcept {
    u = std::clamp(u, 0.0, 1.0);
    if (last_finished) {
        const auto jitter = static_cast<double>(interval_ms) * (0.9 + 0.2 * u);
        const UnixMs due = *last_finished + static_cast<UnixMs>(jitter);
        if (due > now) {
            return due;
        }
    }
    return now + static_cast<UnixMs>(static_cast<double>(startup_spread_ms) * u);
}

void DiskGate::observe(std::int64_t latency_us, UnixMs now) noexcept {
    if (latency_us <= 0) {
        return;
    }
    if (baseline_us_ == 0 || latency_us < baseline_us_) {
        baseline_us_ = latency_us;
    }
    if (latency_us > baseline_us_ * limits_.slow_factor) {
        if (reads_ <= limits_.min_reads) {
            paused_until_ = now + limits_.pause_ms;
        }
        reads_ = std::max(limits_.min_reads, reads_ / 2);
    } else {
        reads_ = std::min(limits_.max_reads, reads_ + 1);
    }
}

bool DiskGate::may_start(UnixMs now, bool client_transfers_active) const noexcept {
    return !client_transfers_active && now >= paused_until_;
}

}  // namespace es::srv::domain
