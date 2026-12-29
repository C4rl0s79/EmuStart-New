#include "es/cli/app/update_scheduler.hpp"

#include "es/common/redact.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>

namespace es::cli::app {

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kRetryMs = 60LL * 60 * 1000;

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return std::unexpected(ClientError{ClientErrc::storage, "baza klienta: " + e.message});
}

bool runtime_package(const std::string& id) {
    const auto kind = api::package_kind_of(id);
    return kind == api::PackageKind::emulator || kind == api::PackageKind::emu_core ||
           kind == api::PackageKind::bios_set;
}

// Przyczyna do zapisu i komunikatu: bez sekretów (adresy CDN z podpisem, tokeny), najwyżej 200 bajtów UTF-8.
std::string reason(const ClientError& e) {
    std::string out = common::redact(e.message);
    if (out.size() > 200) {
        std::size_t cut = 200;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0U) == 0x80U) {
            --cut;  // nie w środku znaku
        }
        out.resize(cut);
        out += "…";
    }
    return out;
}

std::string summary(const UpdateRun& run) {
    boost::json::object o;
    o["applied"] = boost::json::value_from(run.applied);
    o["pending"] = boost::json::value_from(run.pending);
    o["gone"] = boost::json::value_from(run.gone);
    o["failed"] = boost::json::value_from(run.failed);
    o["errors"] = boost::json::value_from(run.errors);
    return boost::json::serialize(o);
}

}  // namespace

UpdateScheduler::UpdateScheduler(PackageInstaller& installer, infra::UpdateStore& store,
                                 std::function<double()> random01)
    : installer_(&installer), store_(&store), random01_(std::move(random01)) {
    if (!random01_) {
        random01_ = [] {
            thread_local std::mt19937_64 gen{std::random_device{}()};
            return std::uniform_real_distribution<double>(0.0, 1.0)(gen);
        };
    }
}

ClientResult<std::int64_t> UpdateScheduler::next_after(std::int64_t now_ms) {
    auto interval = store_->setting("updates.check_interval");
    if (!interval) {
        return from_db(interval.error());
    }
    const std::int64_t base = (*interval && **interval == "weekly") ? 7 * kDayMs : kDayMs;
    const double factor = 0.9 + 0.2 * random01_();  // ±10%, żeby klienci nie pytali naraz
    return now_ms + static_cast<std::int64_t>(std::llround(static_cast<double>(base) * factor));
}

ClientResult<std::optional<UpdateRun>> UpdateScheduler::run_if_due(std::int64_t now_ms, bool force,
                                                                   const InstallOptions& options) {
    auto next = store_->next_check_at();
    if (!next) {
        return from_db(next.error());
    }
    if (!force && *next && now_ms < **next) {
        return std::optional<UpdateRun>{};
    }
    auto checked = installer_->check();
    if (!checked) {
        if (auto s = store_->schedule(now_ms + kRetryMs, R"({"error":"check"})"); !s) {
            return from_db(s.error());
        }
        return std::unexpected(std::move(checked.error()));
    }
    auto policy = store_->setting("updates.apply_policy");
    if (!policy) {
        return from_db(policy.error());
    }
    const bool auto_apply = *policy && **policy == "auto";
    UpdateRun run;
    run.gone = checked->gone;
    for (const api::PackageVersionRef& c : checked->changed) {
        if (!auto_apply && !runtime_package(c.package)) {
            run.pending.push_back(c.package);
            continue;
        }
        if (options.pause && options.pause()) {
            run.interrupted = true;
            break;
        }
        if (auto done = installer_->update(c.package, options); done) {
            run.applied.push_back(c.package);
        } else if (done.error().code == ClientErrc::paused) {
            run.interrupted = true;
            break;
        } else {
            run.failed.push_back(c.package);
            run.errors.push_back(reason(done.error()));
        }
    }
    auto at = next_after(now_ms);
    if (!at) {
        return std::unexpected(std::move(at.error()));
    }
    if (run.interrupted) {
        *at = now_ms;
    } else if (!run.failed.empty()) {
        *at = std::min(*at, now_ms + kRetryMs);  // nieudana aktualizacja: nie czeka doby ani tygodnia
    }
    if (auto s = store_->schedule(*at, summary(run)); !s) {
        return from_db(s.error());
    }
    return std::optional<UpdateRun>(std::move(run));
}

}  // namespace es::cli::app
