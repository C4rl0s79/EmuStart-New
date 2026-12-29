// Kolejka zadań w tle: `jobs` i `job_checkpoints` (ADR 0016).
#include "temp_dir.hpp"

#include "es/srv/domain/jobs.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>

using namespace es::srv::infra;
using es::api::ServerJobKind;
using es::api::ServerJobState;
using es::srv::domain::Id;
using es::srv::domain::job_retry_delay_ms;
using es::srv::domain::kJobMaxAttempts;
using es::srv::domain::UnixMs;

namespace {

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

ServerJobState state_of(JobStore& store, Id id) {
    return store.find(id).value().value().state;
}

}  // namespace

TEST_CASE("JobStore: enqueue istniejacego zadania nie czeka na blokade zapisu", "[fast][jobs]") {
    // Harmonogram woła `enqueue` co sekundę; przy cudzej transakcji zapisu nie może stać `busy_timeout` (5
    // s).
    const testing::TempDir dir;
    auto db = open_and_migrate(dir.file("server.sqlite"));
    REQUIRE(db.has_value());
    JobStore store(*db);
    const Id a = store.enqueue(ServerJobKind::gc, "", 0, 100, 100).value();

    auto other = Database::open(dir.file("server.sqlite"));
    REQUIRE(other.has_value());
    auto held = other->begin();
    REQUIRE(held.has_value());
    const auto start = std::chrono::steady_clock::now();
    bool created = true;
    CHECK(store.enqueue(ServerJobKind::gc, "", 0, 200, 200, &created).value() == a);
    CHECK_FALSE(created);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
}

TEST_CASE("JobStore: aktywne zadanie nie jest dublowane, zakonczone tak", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id a = store.enqueue(ServerJobKind::rom_index, "root:1", 0, 100, 100).value();
    CHECK(store.enqueue(ServerJobKind::rom_index, "root:1", 5, 200, 200).value() == a);
    const Id other = store.enqueue(ServerJobKind::rom_index, "root:2", 0, 100, 100).value();
    CHECK(other != a);
    CHECK(store.enqueue(ServerJobKind::gc, "root:1", 0, 100, 100).value() != a);

    REQUIRE(store.claim_due(100).value().value().id == a);
    CHECK(store.enqueue(ServerJobKind::rom_index, "root:1", 0, 300, 300).value() ==
          a);  // running też aktywne
    REQUIRE(store.complete(a, 300).value());
    CHECK(store.enqueue(ServerJobKind::rom_index, "root:1", 0, 400, 400).value() != a);
}

TEST_CASE("JobStore 5d-7: czyszczenie historii zostawia ostatnie zadanie okresowe (termin harmonogramu)",
          "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const auto finish = [&](ServerJobKind kind, std::string_view target, UnixMs at) {
        const Id id = store.enqueue(kind, target, 0, at, at).value();
        REQUIRE(store.claim_due(at).value().value().id == id);
        REQUIRE(store.complete(id, at).value());
    };
    finish(ServerJobKind::gc, "", 100);
    finish(ServerJobKind::gc, "", 200);
    finish(ServerJobKind::gog_verify, "", 150);
    finish(ServerJobKind::gog_check, "10", 300);  // z celem: znika jak dotąd
    CHECK(store.purge_finished().value() == 2);
    CHECK(store.last_finished(ServerJobKind::gc, "").value() == UnixMs{200});
    CHECK(store.last_finished(ServerJobKind::gog_verify, "").value() == UnixMs{150});
    CHECK_FALSE(store.last_finished(ServerJobKind::gog_check, "10").value().has_value());
    CHECK(store.purge_finished(ServerJobKind::gc).value() == 0);
}

TEST_CASE("JobStore: kolejnosc wedlug priorytetu, potem terminu; przyszly termin czeka", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id late = store.enqueue(ServerJobKind::gc, "a", 0, 50, 0).value();
    const Id early = store.enqueue(ServerJobKind::gc, "b", 0, 10, 0).value();
    const Id urgent = store.enqueue(ServerJobKind::gc, "c", 9, 40, 0).value();
    const Id future = store.enqueue(ServerJobKind::gc, "d", 99, 1'000, 0).value();

    const auto first = store.claim_due(100).value();
    REQUIRE(first);
    CHECK(first->id == urgent);
    CHECK(first->state == ServerJobState::running);
    CHECK(store.claim_due(100).value().value().id == early);
    CHECK(store.claim_due(100).value().value().id == late);
    CHECK_FALSE(store.claim_due(100).value().has_value());
    CHECK(state_of(store, future) == ServerJobState::queued);
    CHECK(store.claim_due(1'000).value().value().id == future);
}

TEST_CASE("JobStore: po restarcie running wraca do kolejki z punktami kontrolnymi", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::gog_verify, "gog", 0, 0, 0).value();
    REQUIRE(store.claim_due(0).value());
    REQUIRE(store.set_checkpoint(id, "cursor", "ab/cd").has_value());
    REQUIRE(store.set_checkpoint(id, "cursor", "ab/ce").has_value());
    REQUIRE(store.set_progress(id, 7, 10, "scan", 5).has_value());

    // Awaria serwera w trakcie paczki: nowy proces, ta sama baza.
    CHECK(store.recover_running(1'000).value() == 1);
    CHECK(state_of(store, id) == ServerJobState::queued);
    const auto again = store.claim_due(1'000).value();
    REQUIRE(again);
    CHECK(again->id == id);
    CHECK(again->progress_done == 7);
    CHECK(again->progress_total == 10);
    CHECK(again->progress_phase == "scan");
    CHECK(store.checkpoint(id, "cursor").value() == "ab/ce");
    CHECK_FALSE(store.checkpoint(id, "brak").value().has_value());

    REQUIRE(store.complete(id, 2'000).value());
    CHECK_FALSE(store.checkpoint(id, "cursor").value().has_value());
}

TEST_CASE("JobStore: faza spoza kontraktu nie jest zapisywana, wersja programu tak", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::client_release_check, "", 0, 0, 0).value();
    REQUIRE(store.claim_due(0).value());
    REQUIRE(store.set_progress(id, 1, 2, "wersja 0.1.956", 5).has_value());
    CHECK(store.find(id).value()->progress_phase == "wersja 0.1.956");
    REQUIRE(store.set_progress(id, 2, 2, "Zła faza!", 6).has_value());
    CHECK(store.find(id).value()->progress_phase.empty());
    CHECK(store.find(id).value()->progress_done == 2);
}

TEST_CASE("JobStore: blad przejsciowy czeka z wykladniczym opoznieniem az do failed", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::gog_check, "", 0, 0, 0).value();
    std::int64_t now = 0;
    for (int attempt = 1; attempt < kJobMaxAttempts; ++attempt) {
        REQUIRE(store.claim_due(now).value().value().id == id);
        REQUIRE(store.fail(id, "siec", false, now).value());
        const JobRecord j = store.find(id).value().value();
        CHECK(j.state == ServerJobState::retry_wait);
        CHECK(j.attempts == attempt);
        CHECK(j.error == "siec");
        CHECK(j.next_run_at == now + job_retry_delay_ms(attempt));
        CHECK_FALSE(store.claim_due(j.next_run_at - 1).value().has_value());
        now = j.next_run_at;
    }
    REQUIRE(store.claim_due(now).value());
    REQUIRE(store.fail(id, "siec", false, now).value());
    CHECK(state_of(store, id) == ServerJobState::failed);
    CHECK_FALSE(store.claim_due(now + 100'000'000).value().has_value());
}

TEST_CASE("JobStore: requeue zeruje proby, blad trwaly konczy od razu", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::gc, "", 0, 0, 0).value();
    REQUIRE(store.claim_due(0).value());
    REQUIRE(store.fail(id, "x", false, 0).value());
    const auto retry_at = store.find(id).value().value().next_run_at;
    REQUIRE(store.claim_due(retry_at).value());
    REQUIRE(store.requeue(id, retry_at).value());
    const JobRecord j = store.find(id).value().value();
    CHECK(j.state == ServerJobState::queued);
    CHECK(j.attempts == 0);
    CHECK_FALSE(j.error.has_value());

    REQUIRE(store.claim_due(retry_at).value());
    REQUIRE(store.fail(id, "zly format", true, retry_at).value());
    CHECK(state_of(store, id) == ServerJobState::failed);
}

TEST_CASE("JobStore: kolejna paczka zachowuje miejsce w kolejce, opoznienie je oddaje", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id first = store.enqueue(ServerJobKind::gog_ingest, "1", 0, 10, 10).value();
    const Id second = store.enqueue(ServerJobKind::gog_ingest, "2", 0, 20, 20).value();
    for (int batch = 0; batch < 3; ++batch) {  // bez opóźnienia: pierwsza gra do końca, druga czeka
        auto claimed = store.claim_due(100 + batch).value();
        REQUIRE(claimed);
        CHECK(claimed->id == first);
        REQUIRE(store.requeue(first, 100 + batch).value());
    }
    auto claimed = store.claim_due(200).value();
    REQUIRE(claimed);
    REQUIRE(store.requeue(first, 200, 5000).value());  // czeka na coś: kolej drugiej
    claimed = store.claim_due(300).value();
    REQUIRE(claimed);
    CHECK(claimed->id == second);
}

TEST_CASE("JobStore: restart serwera w trakcie pobierania nie oddaje miejsca w kolejce", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id first = store.enqueue(ServerJobKind::gog_ingest, "1", 0, 10, 10).value();
    REQUIRE(store.claim_due(100).value().value().id == first);
    const Id second = store.enqueue(ServerJobKind::gog_ingest, "2", 0, 200, 200).value();  // dodana w trakcie
    CHECK(store.recover_running(1'000).value() == 1);
    CHECK(store.claim_due(1'000).value().value().id == first);
    REQUIRE(store.complete(first, 1'100).value());
    CHECK(store.claim_due(1'100).value().value().id == second);
}

TEST_CASE("JobStore: anulowane w trakcie paczki zostaje anulowane", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::gc, "", 0, 0, 0).value();
    REQUIRE(store.claim_due(0).value());
    REQUIRE(store.set_checkpoint(id, "k", "v").has_value());
    REQUIRE(store.cancel(id, 1).value());
    CHECK_FALSE(store.checkpoint(id, "k").value().has_value());

    CHECK_FALSE(store.complete(id, 2).value());
    CHECK_FALSE(store.requeue(id, 2).value());
    CHECK_FALSE(store.fail(id, "x", false, 2).value());
    CHECK_FALSE(store.cancel(id, 2).value());
    CHECK(state_of(store, id) == ServerJobState::cancelled);
    CHECK_FALSE(store.find(12345).value().has_value());
}

TEST_CASE("JobStore: pause, resume i retry tylko z dozwolonych stanow; lista z filtrem", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id a = store.enqueue(ServerJobKind::gc, "", 0, 0, 10).value();
    bool created = true;
    CHECK(store.enqueue(ServerJobKind::gc, "", 0, 0, 11, &created).value() == a);
    CHECK_FALSE(created);
    CHECK(store.resume(a, 20).value() == false);  // nie jest wstrzymane
    CHECK(store.pause(a, 20).value());
    CHECK(state_of(store, a) == ServerJobState::paused);
    CHECK_FALSE(store.claim_due(100).value().has_value());  // wstrzymane nie rusza
    CHECK(store.resume(a, 30).value());
    CHECK(store.claim_due(100).value()->id == a);
    REQUIRE(store.fail(a, "zly", true, 40).value());
    CHECK(store.pause(a, 50).value() == false);
    CHECK(store.retry(a, 60).value());
    const auto again = store.find(a).value().value();
    CHECK(again.state == ServerJobState::queued);
    CHECK(again.attempts == 0);
    CHECK(again.created_at == 10);
    CHECK(again.updated_at == 60);
    const Id b = store.enqueue(ServerJobKind::rom_index, "1", 0, 0, 70).value();
    CHECK(store.list(std::nullopt, std::nullopt, 10).value().front().id == b);  // najnowsze najpierw
    CHECK(store.list(std::nullopt, ServerJobKind::gc, 10).value().size() == 1);
    CHECK(store.list(ServerJobState::failed, std::nullopt, 10).value().empty());
}

TEST_CASE("8-103: start wznawia wstrzymane, retry nie tworzy drugiego aktywnego zadania", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id old = store.enqueue(ServerJobKind::rom_index, "", 0, 0, 0).value();
    REQUIRE(store.claim_due(1).value().has_value());
    REQUIRE(store.fail(old, "zly", true, 1).value());
    const Id planned = store.enqueue(ServerJobKind::rom_index, "", 0, 90'000, 2).value();
    REQUIRE(planned != old);
    CHECK(store.retry(old, 10).value());
    CHECK(state_of(store, old) == ServerJobState::failed);
    CHECK(store.find(planned).value()->next_run_at == 10);

    REQUIRE(store.pause(planned, 11).value());
    CHECK(store.run_now(planned, 12).value() == false);
    CHECK(store.start(planned, 12).value());
    CHECK(state_of(store, planned) == ServerJobState::queued);
    CHECK(store.start(old, 12).value() == false);
}

TEST_CASE("JobStore: zadanie wstrzymane w trakcie paczki zostaje wstrzymane", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id id = store.enqueue(ServerJobKind::gc, "", 0, 0, 0).value();
    REQUIRE(store.claim_due(1).value().has_value());  // paczka w toku (running)
    REQUIRE(store.pause(id, 2).value());              // panel wstrzymuje
    CHECK_FALSE(store.complete(id, 3).value());       // koniec paczki nie zmienia stanu
    CHECK_FALSE(store.requeue(id, 3).value());
    CHECK(state_of(store, id) == ServerJobState::paused);
}

TEST_CASE("JobStore: cancel_queued i purge_finished zachowuja zadanie running", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id running_id = store.enqueue(ServerJobKind::gc, "r", 10, 0, 1).value();
    REQUIRE(store.claim_due(1).value()->id == running_id);

    const Id queued_check = store.enqueue(ServerJobKind::gog_check, "100", 0, 0, 2).value();
    const Id queued_ingest = store.enqueue(ServerJobKind::gog_ingest, "200", 0, 0, 3).value();
    const Id done_id = store.enqueue(ServerJobKind::rom_index, "1", 0, 0, 4).value();
    REQUIRE(store.cancel(done_id, 5).value());

    // Anuluje tylko queued/paused/retry_wait wskazanego rodzaju, nie rusza innych ani running.
    CHECK(store.cancel_queued(10, ServerJobKind::gog_check).value() == 1);
    CHECK(state_of(store, queued_check) == ServerJobState::cancelled);
    CHECK(state_of(store, queued_ingest) == ServerJobState::queued);
    CHECK(state_of(store, running_id) == ServerJobState::running);

    // purge_finished usuwa tylko completed/cancelled/failed; queued i running zostają.
    CHECK(store.purge_finished().value() == 2);
    CHECK_FALSE(store.find(queued_check).value().has_value());
    CHECK_FALSE(store.find(done_id).value().has_value());
    CHECK(store.find(queued_ingest).value().has_value());
    CHECK(store.find(running_id).value().has_value());
}

TEST_CASE("JobStore: set_progress i set_checkpoint po anulowaniu albo usunieciu sa no-op", "[fast][jobs]") {
    Database db = migrated();
    JobStore store(db);
    const Id j1 = store.enqueue(ServerJobKind::gc, "a", 0, 100, 100).value();
    REQUIRE(store.claim_due(100).value().has_value());
    REQUIRE(store.cancel(j1, 150).value());
    CHECK(store.set_progress(j1, 5, 10, "p", 160).has_value());
    CHECK(store.set_checkpoint(j1, "cp", "late").has_value());
    CHECK(state_of(store, j1) == ServerJobState::cancelled);
    CHECK(store.find(j1).value()->progress_done == 0);
    CHECK_FALSE(store.checkpoint(j1, "cp").value().has_value());

    REQUIRE(store.purge_finished().value() == 1);
    CHECK_FALSE(store.find(j1).value().has_value());
    CHECK(store.set_progress(j1, 5, 10, "p", 170).has_value());
    CHECK(store.set_checkpoint(j1, "cp", "after purge").has_value());
}
