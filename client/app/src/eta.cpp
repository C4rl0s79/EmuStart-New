#include "es/cli/app/eta.hpp"

namespace es::cli::app {

std::optional<double> Eta::update(double now_s, double done, double total) {
    if (total <= 0 || done < 0) {
        samples_.clear();
        return std::nullopt;
    }
    if (!samples_.empty() && done < samples_.back().second) {
        samples_.clear();  // postęp cofnięty (nowy plik, ponowienie): liczymy od nowa
    }
    samples_.emplace_back(now_s, done);
    while (samples_.size() > 2 && now_s - samples_[1].first >= window_) {
        samples_.pop_front();
    }
    const auto& [t0, d0] = samples_.front();
    const double dt = now_s - t0;
    const double dd = done - d0;
    if (dt < 2.0 || dd <= 0) {
        return std::nullopt;
    }
    const double left = total - done;
    return left <= 0 ? 0.0 : left / (dd / dt);
}

}  // namespace es::cli::app
