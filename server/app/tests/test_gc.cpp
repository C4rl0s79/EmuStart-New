// Zadanie `gc` w wykonawcy: paczki z punktem kontrolnym i wyłączność z zapisem magazynu (ARCHITECTURE §5).
#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/app/gc.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <vector>

using namespace es::srv::app;
using namespace es::srv::infra;
using es::api::ServerJobKind;
using es::api::ServerJobState;
namespace mf = es::manifest;
namespace crypto = es::crypto;

namespace {

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_gc_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

// Wersja z jednym plikiem z podanych kawałków, zatwierdzona z okresem łaski 10 ms.
void publish(ContentStore& store, const std::vector<std::string>& pieces, const std::string& label,
             std::int64_t now) {
    mf::File f;
    f.path = "a.bin";
    std::string whole;
    for (const std::string& p : pieces) {
        const mf::Chunk c{crypto::sha256(p), whole.size(), p.size(), p.size(),
                          es::api::ChunkCompression::none};
        REQUIRE(store.put_chunk(c, std::vector<std::uint8_t>(p.begin(), p.end())).has_value());
        f.chunks.push_back(c);
        whole += p;
    }
    f.size = whole.size();
    f.sha256 = crypto::sha256(whole);
    const auto m = mf::make_manifest(mf::Unit{es::api::UnitKind::depot, "u"}, {f});
    REQUIRE(m.has_value());
    const std::string mbytes = mf::serialize(*m);
    REQUIRE(store.put_manifest(mbytes).has_value());
    mf::EsIndex x;
    x.package_kind = es::api::PackageKind::gog_game;
    x.package_id = "gog:3";
    x.release_label = label;
    x.source_type = es::api::ReleaseSourceType::gog_build;
    x.source_fields["build_id"] = "1";
    x.install_dir = "Gra";
    x.units = {mf::describe_unit(*m, mbytes)};
    const auto id = store.stage_version(mf::serialize(x), "gog:3", "Gra", now).value();
    REQUIRE(store.commit_version(id, now, 10).has_value());
}

}  // namespace

TEST_CASE("Zadanie gc: paczki z punktem kontrolnym az do konca", "[fast][jobs][gc]") {
    const Dir dir;
    Database db = migrated();
    ContentStore content(dir.path, db);
    JobStore jobs(db);
    JobExecutor exec(jobs);
    exec.on(ServerJobKind::gc, make_gc_handler(content, jobs, 1));
    publish(content, {"a1", "a2", "a3"}, "1", 0);
    publish(content, {"b1"}, "2", 1);

    const auto id = jobs.enqueue(ServerJobKind::gc, "", 0, 100, 100).value();
    int steps = 0;
    for (;;) {
        const auto job = exec.run_one(100).value();
        REQUIRE(job.has_value());
        ++steps;
        if (job->state != ServerJobState::queued) {
            CHECK(job->state == ServerJobState::completed);
            break;
        }
        CHECK(jobs.checkpoint(id, "gc").value().has_value());
        const auto rec = jobs.find(id).value().value();  // postęp: pozycja na zamrożonej liście z 4
        CHECK(rec.progress_phase == "delete");
        CHECK(rec.progress_done == steps);
        CHECK(rec.progress_total == 4);
    }
    CHECK(steps == 4);  // a1, a2, a3, manifest wersji 1
    CHECK_FALSE(content.find_chunk(crypto::sha256("a1")).value().has_value());
    CHECK(content.find_chunk(crypto::sha256("b1")).value().has_value());
}

TEST_CASE("Zadanie gc: aktywne zadanie piszace wstrzymuje GC i konczy rozpoczety przebieg",
          "[fast][jobs][gc]") {
    const Dir dir;
    Database db = migrated();
    ContentStore content(dir.path, db);
    JobStore jobs(db);
    JobExecutor exec(jobs);
    exec.on(ServerJobKind::gc, make_gc_handler(content, jobs, 1));
    publish(content, {"a1", "a2", "a3"}, "1", 0);
    publish(content, {"b1"}, "2", 1);

    const auto gc = jobs.enqueue(ServerJobKind::gc, "", 5, 100, 100).value();
    REQUIRE(exec.run_one(100).value().value().state == ServerJobState::queued);  // jedna paczka usunięta
    // Import zaczyna przesyłać chunki do magazynu.
    REQUIRE(jobs.enqueue(ServerJobKind::emu_ingest, "retroarch", 0, 100, 100).has_value());
    const auto done = exec.run_one(101).value().value();
    CHECK(done.id == gc);
    CHECK(done.state == ServerJobState::completed);
    const auto left = [&] {
        int n = 0;
        for (const char* c : {"a1", "a2", "a3"}) {
            n += content.find_chunk(crypto::sha256(c)).value().has_value() ? 1 : 0;
        }
        return n;
    };
    CHECK(left() == 2);  // usunięta tylko pierwsza paczka

    auto s = db.prepare("SELECT phase, error FROM gc_runs");
    REQUIRE(s.has_value());
    REQUIRE(s->step().value());
    CHECK(s->column_text(0) == "done");
    CHECK(s->column_text(1) == "przerwane: zapis magazynu");

    // Nowy przebieg przy trwającym imporcie nie zaczyna się: czeka na jego koniec.
    REQUIRE(jobs.enqueue(ServerJobKind::gc, "", 5, 200, 200).has_value());
    const auto waiting = exec.run_one(200).value().value();
    CHECK(waiting.state == ServerJobState::queued);
    CHECK(waiting.next_run_at > 200);
    CHECK(left() == 2);
}

TEST_CASE("8-102: zadania zaplanowane na pozniej nie wstrzymuja GC, wstrzymane po starcie tak",
          "[fast][jobs][gc]") {
    const Dir dir;
    Database db = migrated();
    ContentStore content(dir.path, db);
    JobStore jobs(db);
    JobExecutor exec(jobs);
    exec.on(ServerJobKind::gc, make_gc_handler(content, jobs, 100));
    publish(content, {"a1"}, "1", 0);
    publish(content, {"b1"}, "2", 1);
    const auto there = [&] { return content.find_chunk(crypto::sha256("a1")).value().has_value(); };
    // Jak harmonogram dobowy: zawsze jest w kolejce następne sprawdzanie.
    for (const auto kind : {ServerJobKind::rom_index, ServerJobKind::client_release_check}) {
        REQUIRE(jobs.enqueue(kind, "", 0, 90'000'000, 100).has_value());
    }
    const auto download = jobs.enqueue(ServerJobKind::gog_ingest, "7", 9, 100, 100).value();
    REQUIRE(jobs.claim_due(100).value().has_value());
    REQUIRE(jobs.set_checkpoint(download, "phase", "chunks").has_value());
    REQUIRE(jobs.pause(download, 100).value());

    REQUIRE(jobs.enqueue(ServerJobKind::gc, "", 0, 100, 100).has_value());
    const auto waiting = exec.run_one(100).value().value();
    CHECK(waiting.state == ServerJobState::queued);
    CHECK(there());
    REQUIRE(jobs.cancel(download, 101).value());
    // 8-105: liczenie sum nie pisze do magazynu; nieudane pobieranie traci punkty kontrolne razem z plikami.
    const auto put = [&](std::int64_t job) {  // set_checkpoint zapisuje tylko zadaniu w toku
        auto s = db.prepare("INSERT INTO job_checkpoints(job_id, key, value) VALUES(?1, 'phase', 'chunks')")
                     .value();
        REQUIRE(s.bind_int(1, job).has_value());
        return s.step();
    };
    const auto sums = jobs.enqueue(ServerJobKind::rom_index, "checksums", -1, 100, 100).value();
    REQUIRE(put(sums).has_value());
    const auto failed = jobs.enqueue(ServerJobKind::gog_ingest, "8", 0, 90'000'000, 100).value();
    REQUIRE(put(failed).has_value());
    REQUIRE(db.execute("UPDATE jobs SET state = 'failed' WHERE target = '8'").has_value());
    REQUIRE(db.execute("UPDATE jobs SET next_run_at = 90000000 WHERE target = 'checksums'").has_value());

    // Bez zgody nic nie znika.
    REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('gc.held', '1')").has_value());
    CHECK(content.gc_preview(waiting.next_run_at).value().held);
    REQUIRE(exec.run_one(waiting.next_run_at).value().value().state == ServerJobState::completed);
    CHECK(there());
    REQUIRE(content.gc_allow().has_value());
    REQUIRE(jobs.enqueue(ServerJobKind::gc, "", 0, 200, 200).has_value());
    REQUIRE(exec.run_one(waiting.next_run_at).value().value().state == ServerJobState::completed);
    CHECK_FALSE(there());
    CHECK_FALSE(jobs.checkpoint(failed, "phase").value().has_value());
    CHECK(jobs.checkpoint(sums, "phase").value().has_value());
}

TEST_CASE("8-105: serwer z plikami pyta przed pierwszym usuwaniem, pusty nie", "[fast][jobs][gc]") {
    for (const bool used : {false, true}) {
        auto db = Database::open_memory().value();
        REQUIRE(migrate(db, server_migrations().first(40)).has_value());
        if (used) {
            REQUIRE(db.execute("INSERT INTO chunks(sha256, size, csize, comp, loc_kind) "
                               "VALUES(zeroblob(32), 1, 1, 'none', 'store')")
                        .has_value());
        }
        REQUIRE(migrate(db, server_migrations()).has_value());
        const Dir dir;
        ContentStore content(dir.path, db);
        CHECK(content.gc_held().value() == used);
    }
}

TEST_CASE("Zadanie gc 8-23: stary plik bez wiersza znika, plik z wierszem zostaje", "[fast][jobs][gc]") {
    const Dir dir;
    Database db = migrated();
    ContentStore content(dir.path, db);
    JobStore jobs(db);
    JobExecutor exec(jobs);
    exec.on(ServerJobKind::gc, make_gc_handler(content, jobs, 100));
    publish(content, {"b1"}, "1", 0);
    const auto file = [&](const std::string& text) {
        const std::string hex = crypto::to_hex(crypto::sha256(text));
        return dir.path / "chunks" / hex.substr(0, 2) / hex.substr(2, 2) / hex;
    };
    std::filesystem::create_directories(file("sierota").parent_path());
    std::ofstream(file("sierota"), std::ios::binary) << "sierota";
    for (const char* text : {"sierota", "b1"}) {
        std::filesystem::last_write_time(
            file(text), std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    }
    std::mutex mu;
    REQUIRE(jobs.enqueue(ServerJobKind::gc, "", 0, 100, 100).has_value());
    {
        const DbLock lock(mu);
        REQUIRE(exec.run_one(100).value().value().state == ServerJobState::completed);
    }
    CHECK_FALSE(std::filesystem::exists(file("sierota")));
    CHECK(std::filesystem::exists(file("b1")));
}
