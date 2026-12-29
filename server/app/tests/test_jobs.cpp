// Wykonawca zadań w tle: paczki, wznowienie od punktu kontrolnego, błędy obsługi (ADR 0016).
#include "es/api/job_text.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace es::srv::app;
using namespace es::srv::infra;
using es::api::ServerJobKind;
using es::api::ServerJobState;
using es::srv::domain::Id;

namespace {

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

}  // namespace

TEST_CASE("JobExecutor: paczki z punktem kontrolnym az do konca", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    int calls = 0;
    exec.on(ServerJobKind::rom_index, [&calls](JobContext& ctx) {
        ++calls;
        const int done = std::stoi(ctx.checkpoint("n").value().value_or("0")) + 1;
        REQUIRE(ctx.set_checkpoint("n", std::to_string(done)).has_value());
        REQUIRE(ctx.set_progress(done, 3).has_value());
        return JobStep{done < 3 ? JobOutcome::more : JobOutcome::done, {}};
    });

    CHECK_FALSE(exec.run_one(0).value().has_value());  // pusta kolejka
    const Id id = store.enqueue(ServerJobKind::rom_index, "r", 0, 0, 0).value();
    CHECK(exec.run_one(1).value().value().state == ServerJobState::queued);
    CHECK(exec.run_one(2).value().value().state == ServerJobState::queued);
    const JobRecord last = exec.run_one(3).value().value();
    CHECK(last.id == id);
    CHECK(last.state == ServerJobState::completed);
    CHECK(last.progress_done == 3);
    CHECK(calls == 3);
    CHECK_FALSE(exec.run_one(4).value().has_value());
}

TEST_CASE("JobExecutor: wyjatek obslugi to blad przejsciowy, brak obslugi i fatal to failed",
          "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    exec.on(ServerJobKind::gc, [](JobContext&) -> JobStep { throw std::runtime_error("dysk"); });
    exec.on(ServerJobKind::gog_check, [](JobContext&) { return JobStep{JobOutcome::fatal, "zly format"}; });

    REQUIRE(store.enqueue(ServerJobKind::gc, "", 2, 0, 0).has_value());
    const JobRecord thrown = exec.run_one(0).value().value();
    CHECK(thrown.state == ServerJobState::retry_wait);
    CHECK(thrown.error == "dysk");
    CHECK(thrown.attempts == 1);

    REQUIRE(store.enqueue(ServerJobKind::gog_check, "", 1, 0, 0).has_value());
    const JobRecord fatal = exec.run_one(0).value().value();
    CHECK(fatal.state == ServerJobState::failed);
    CHECK(fatal.error == "zly format");

    REQUIRE(store.enqueue(ServerJobKind::dat_load, "", 0, 0, 0).has_value());
    const JobRecord orphan = exec.run_one(0).value().value();
    CHECK(orphan.state == ServerJobState::failed);
    CHECK(orphan.error.has_value());
}

TEST_CASE("JobExecutor: zadanie anulowane w trakcie paczki zostaje anulowane", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    exec.on(ServerJobKind::gc, [&store](JobContext& ctx) {
        REQUIRE(store.cancel(ctx.job().id, ctx.now()).value());
        return JobStep{JobOutcome::more, {}};
    });
    REQUIRE(store.enqueue(ServerJobKind::gc, "", 0, 0, 0).has_value());
    CHECK(exec.run_one(0).value().value().state == ServerJobState::cancelled);
    CHECK_FALSE(exec.run_one(1).value().has_value());
}

TEST_CASE("Scheduler: tick nie dubluje, kolejny termin po interwale z jitterem", "[fast][jobs]") {
    constexpr es::srv::domain::UnixMs kHour = 3'600'000;
    Database db = migrated();
    JobStore store(db);
    Scheduler sched(store, {ScheduleEntry{ServerJobKind::gc, "", kHour, 0}}, 42);

    const es::srv::domain::UnixMs t0 = 100 * kHour;
    REQUIRE(sched.tick(t0).has_value());
    REQUIRE(sched.tick(t0 + 1).has_value());
    // Nigdy nie biegło: termin w oknie rozruchu (10 min), jedno zadanie.
    const auto first = store.claim_due(t0 + 600'000).value();
    REQUIRE(first.has_value());
    CHECK_FALSE(store.claim_due(t0 + 600'000).value().has_value());

    const es::srv::domain::UnixMs done_at = t0 + 700'000;
    REQUIRE(store.complete(first->id, done_at).value());
    REQUIRE(sched.tick(done_at + 1).has_value());
    CHECK_FALSE(store.claim_due(done_at + kHour * 9 / 10 - 1).value().has_value());
    const auto second = store.claim_due(done_at + kHour * 11 / 10).value();
    REQUIRE(second.has_value());
    CHECK(second->id != first->id);
    CHECK(second->next_run_at >= done_at + kHour * 9 / 10);
}

TEST_CASE("JobExecutor 5d-4: activity pokazuje biezacy krok (rodzaj, cel, faza, postep), potem nic",
          "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    std::optional<JobActivity> seen;
    exec.on(ServerJobKind::rom_index, [&](JobContext& ctx) {
        REQUIRE(ctx.set_progress(3, 4, "scan").has_value());
        seen = exec.activity();
        return JobStep{JobOutcome::done, {}};
    });
    CHECK_FALSE(exec.activity().has_value());
    REQUIRE(store.enqueue(ServerJobKind::rom_index, "7", 0, 0, 0).has_value());
    REQUIRE(exec.run_one(1).value().has_value());
    REQUIRE(seen.has_value());
    CHECK(seen->kind == ServerJobKind::rom_index);
    CHECK(seen->target == "7");
    CHECK(seen->phase == "scan");
    CHECK(seen->done == 3);
    CHECK(seen->total == 4);
    CHECK_FALSE(exec.activity().has_value());
    CHECK(es::api::job_kind_text(ServerJobKind::rom_index) == "Szukanie gier w folderach");
    CHECK(es::api::job_phase_text("scan") == "katalogi");
    CHECK(es::api::job_phase_text("nieznana") == "nieznana");

    // Kolejna paczka zadania: przed `set_progress` widać postęp poprzedniej (bez znikania fazy).
    std::optional<JobActivity> at_start;
    exec.on(ServerJobKind::gc, [&](JobContext& ctx) {
        at_start = exec.activity();
        if (ctx.checkpoint("n").value()) {
            return JobStep{JobOutcome::done, {}};
        }
        REQUIRE(ctx.set_checkpoint("n", "1").has_value());
        REQUIRE(ctx.set_progress(1, 2, "delete").has_value());
        return JobStep{JobOutcome::more, {}};
    });
    REQUIRE(store.enqueue(ServerJobKind::gc, "", 0, 2, 2).has_value());
    REQUIRE(exec.run_one(3).value().has_value());
    REQUIRE(exec.run_one(4).value().has_value());
    REQUIRE(at_start.has_value());
    CHECK(at_start->phase == "delete");
    CHECK(at_start->done == 1);
    CHECK(at_start->total == 2);
}

TEST_CASE("8-103: krok, ktorego wyniku nie dalo sie zapisac, rusza ponownie bez restartu", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    int calls = 0;
    exec.on(ServerJobKind::rom_index, [&calls](JobContext&) {
        ++calls;
        return JobStep{JobOutcome::done, {}};
    });
    const Id id = store.enqueue(ServerJobKind::rom_index, "", 0, 0, 0).value();
    REQUIRE(db.execute("CREATE TRIGGER pelny_dysk BEFORE UPDATE ON jobs WHEN NEW.state = 'completed' "
                       "BEGIN SELECT RAISE(ABORT, 'pelny dysk'); END")
                .has_value());
    CHECK_FALSE(exec.run_one(1).has_value());
    CHECK(store.find(id).value()->state == ServerJobState::running);
    REQUIRE(db.execute("DROP TRIGGER pelny_dysk").has_value());
    CHECK(exec.run_one(2).value().value().state == ServerJobState::completed);
    CHECK(calls == 2);
}

TEST_CASE("8-103: pozycje zadania pamietane po nazwie", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    JobExecutor exec(store);
    std::vector<std::string> list{"1", "2", "3"};
    std::vector<std::string> seen;
    exec.on(ServerJobKind::rom_index, [&](JobContext& ctx) {
        auto done = ctx.done_items().value();
        for (const std::string& item : list) {
            if (!done.contains(item)) {
                seen.push_back(item);
                done.insert(item);
                REQUIRE(ctx.set_done_items(done).has_value());
                return JobStep{JobOutcome::more, {}};
            }
        }
        return JobStep{JobOutcome::done, {}};
    });
    REQUIRE(store.enqueue(ServerJobKind::rom_index, "", 0, 0, 0).has_value());
    REQUIRE(exec.run_one(1).has_value());
    list = {"0", "2", "3"};  // pierwsza zrobiona zniknęła, doszła nowa
    while (exec.run_one(2).value().value().state != ServerJobState::completed) {
    }
    CHECK(seen == std::vector<std::string>{"1", "0", "2", "3"});
}
