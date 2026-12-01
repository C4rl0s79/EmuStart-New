// Wykonawca zadań w tle: paczki, wznowienie od punktu kontrolnego, błędy obsługi (ADR 0016).
#include "es/srv/app/jobs.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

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
