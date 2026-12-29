#include "es/srv/app/gc.hpp"

#include "es/srv/app/db_lock.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <optional>
#include <span>
#include <string>

namespace es::srv::app {

namespace {

constexpr std::array kStoreWriters{api::ServerJobKind::gog_ingest, api::ServerJobKind::emu_ingest,
                                   api::ServerJobKind::rom_index, api::ServerJobKind::client_release_check};

constexpr std::string_view kCheckpoint = "gc";
constexpr std::size_t kStrayBatch = 1000;
constexpr domain::UnixMs kWaitMs = domain::UnixMs{10} * 60 * 1000;

std::string encode(const infra::GcRun& r) {
    return std::to_string(r.run_id) + " " + std::to_string(r.max_version_id) + " " +
           std::to_string(r.position) + " " + std::to_string(r.total);
}

std::optional<infra::GcRun> decode(std::string_view s) {
    infra::GcRun r;
    const char* p = s.data();
    const char* end = s.data() + s.size();  // NOLINT(*-pointer-arithmetic)
    for (auto* field : {&r.run_id, &r.max_version_id}) {
        const auto [next, ec] = std::from_chars(p, end, *field);
        if (ec != std::errc{} || next == end || *next != ' ') {
            return std::nullopt;
        }
        p = next + 1;  // NOLINT(*-pointer-arithmetic)
    }
    for (auto* field : {&r.position, &r.total}) {
        const auto [next, ec] = std::from_chars(p, end, *field);
        const bool last = field == &r.total;
        if (ec != std::errc{} || (last ? next != end : next == end || *next != ' ')) {
            return std::nullopt;
        }
        p = last ? end : next + 1;  // NOLINT(*-pointer-arithmetic)
    }
    return r;
}

}  // namespace

JobHandler make_gc_handler(infra::ContentStore& store, infra::JobStore& jobs, std::size_t batch) {
    return [&store, &jobs, batch](JobContext& ctx) -> JobStep {
        const auto writing = jobs.any_started(kStoreWriters, ctx.now());
        const auto saved = ctx.checkpoint(kCheckpoint);
        const auto held = store.gc_held();
        if (!writing || !saved || !held) {
            return {JobOutcome::retry, "baza: stan zadań"};
        }
        std::optional<infra::GcRun> run;
        if (*saved) {
            run = decode(**saved);
            if (!run) {
                return {JobOutcome::fatal, "uszkodzony punkt kontrolny GC"};
            }
        }
        if (*writing) {
            if (run) {
                if (auto f = store.gc_finish(run->run_id, ctx.now(), "przerwane: zapis magazynu"); !f) {
                    return {JobOutcome::retry, f.error().message};
                }
                return {JobOutcome::done, {}};
            }
            return {JobOutcome::more, {}, kWaitMs};  // rusza po zakończeniu zapisu
        }
        if (!run) {
            if (*held) {
                std::cerr << "es-server: nieuzywane pliki czekaja na zgode w panelu (Co robi serwer)\n";
                return {JobOutcome::done, {}};
            }
            if (auto p = ctx.set_progress(0, 0, "freeze"); !p) {
                return {JobOutcome::retry, p.error().message};
            }
            auto frozen = store.gc_freeze(ctx.now(), [] { DbLock::unlocked([] {}); });
            if (!frozen) {
                return {JobOutcome::retry, frozen.error().message};
            }
            run = *frozen;
        }
        auto next = store.gc_delete(*run, batch);
        if (!next) {
            return {JobOutcome::retry, next.error().message};
        }
        if (!*next) {
            const auto files = DbLock::unlocked([&] { return store.old_chunk_files(); });
            for (std::size_t at = 0; at < files.size(); at += kStrayBatch) {
                const auto part = std::span(files).subspan(at, std::min(kStrayBatch, files.size() - at));
                if (auto r = store.remove_stray_chunks(part); !r) {
                    return {JobOutcome::retry, r.error().message};
                }
                DbLock::unlocked([] {});  // między paczkami baza jest dla klientów
            }
            if (auto f = store.gc_finish(run->run_id, ctx.now()); !f) {
                return {JobOutcome::retry, f.error().message};
            }
            return {JobOutcome::done, {}};
        }
        if (auto cp = ctx.set_checkpoint(kCheckpoint, encode(**next)); !cp) {
            return {JobOutcome::retry, cp.error().message};
        }
        const auto done = static_cast<std::int64_t>((*next)->position);
        if (auto p = ctx.set_progress(done, static_cast<std::int64_t>((*next)->total), "delete"); !p) {
            return {JobOutcome::retry, p.error().message};
        }
        return {JobOutcome::more, {}};
    };
}

}  // namespace es::srv::app
