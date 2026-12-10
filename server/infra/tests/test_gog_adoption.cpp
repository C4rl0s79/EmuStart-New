// Przejęcie GogGui (ADR 0016, 5b-2): dziennik `gog_adoption`, przeniesienie katalogu, blokada, proces po
// nazwie.
#include "temp_dir.hpp"

#include "es/srv/infra/gog_adoption.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

using namespace es::srv::infra;
using es::api::GogAdoptPhase;
using es::api::ServerJobState;
namespace fs = std::filesystem;

TEST_CASE("GogAdoptionStore: start, fazy, przeniesienie z korzeniem, ponowienie", "[fast][gog_adopt]") {
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    auto ins =
        db.prepare("INSERT INTO library_roots(kind, path, created_at) VALUES('gog', 'D:/gog/_depots', 1)");
    REQUIRE(ins->step().has_value());
    GogAdoptionStore store(db);
    CHECK_FALSE(store.get().value().has_value());

    REQUIRE(store.begin(1, "D:/gog/_depots", "D:/data/store/gog", 5).has_value());
    auto row = store.get().value().value();
    CHECK(row.state == ServerJobState::queued);
    CHECK_FALSE(row.phase.has_value());
    CHECK(row.started_at == 5);

    REQUIRE(store.set_phase(GogAdoptPhase::marked).has_value());
    REQUIRE(store.set_state(ServerJobState::failed, 9).has_value());
    REQUIRE(store.begin(1, "ignorowane", "ignorowane", 10).has_value());  // ponowienie: faza zostaje
    row = store.get().value().value();
    CHECK(row.state == ServerJobState::queued);
    CHECK(row.phase == GogAdoptPhase::marked);
    CHECK(row.source_path == "D:/gog/_depots");
    CHECK_FALSE(row.finished_at.has_value());

    REQUIRE(store.mark_moved().has_value());
    CHECK(store.get().value()->phase == GogAdoptPhase::moved);
    auto path = db.prepare("SELECT path FROM library_roots WHERE id = 1");
    REQUIRE(path->step().value());
    CHECK(path->column_text(0) == "D:/data/store/gog");
}

TEST_CASE("Przejecie: ten sam wolumin, przeniesienie, plik otwarty w zrodle, blokada", "[fast][gog_adopt]") {
    const testing::TempDir dir;
    const fs::path src = dir.path() / "_depots";
    const fs::path dst = dir.path() / "store" / "gog";
    fs::create_directories(src);
    fs::create_directories(dst.parent_path());
    CHECK(same_volume(src, dst.parent_path()) == true);
    CHECK_FALSE(same_volume(dir.path() / "brak", src).has_value());

    REQUIRE(write_text_atomic(src / "archive.json", R"({"format":"x"})"));
    CHECK(testing::read_file(src / "archive.json") == R"({"format":"x"})");

    {
        std::ifstream open_file(src / "archive.json");  // jak klient SMB albo GogGui z otwartym plikiem
        REQUIRE(open_file.is_open());
        CHECK(move_dir(src, dst).error() == MoveDirErrc::in_use);
    }
    REQUIRE(move_dir(src, dst).has_value());
    CHECK(fs::exists(dst / "archive.json"));
    CHECK_FALSE(fs::exists(src));

    auto lock = ExclusiveLock::open(dst / "es-server.lock");
    REQUIRE(lock.has_value());
    CHECK_FALSE(ExclusiveLock::open(dst / "es-server.lock").has_value());
    CHECK(move_dir(dst, src).error() == MoveDirErrc::in_use);  // blokada trzyma katalog
    lock.reset();
    CHECK(ExclusiveLock::open(dst / "es-server.lock").has_value());
}

TEST_CASE("Przejecie: proces po nazwie programu", "[fast][gog_adopt]") {
    CHECK(process_running(L"es_srv_infra_tests.exe"));
    CHECK(process_running(L"ES_SRV_INFRA_TESTS.EXE"));
    CHECK_FALSE(process_running(L"nie-ma-takiego-programu-es.exe"));
}
