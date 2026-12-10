// Przejęcie archiwum GogGui (5b-2): fazy checked → marked → moving → moved na sztucznym archiwum, odmowy,
// plik otwarty w źródle, wznowienie po awarii w fazie `moving`.
#include "es/srv/app/jobs.hpp"
#include "es/srv/gog_adopt/gog_adopt.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace fs = std::filesystem;
using namespace es::srv;
using es::api::ErrorCode;
using es::api::GogAdoptPhase;
using es::api::ServerJobState;

namespace {

constexpr std::string_view kGogGui = R"({"format":"goggui-depot-archive","version":1})";

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write(const fs::path& p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string record(std::string_view state) {
    return std::string(R"({"format":"goggui-depot-archive","state":")") + std::string(state) +
           R"(","depots":[]})";
}

std::string utf8(const fs::path& p) {
    const std::u8string u = p.u8string();
    return {u.begin(), u.end()};
}

struct Fixture {
    Fixture() : dir(fs::temp_directory_path() / ("es_adopt_" + std::to_string(std::random_device{}()))) {
        write(source() / "archive.json", kGogGui);
        write(source() / "chunks" / "ab" / "cd" / "abcd0000", "chunk");
        write(source() / "chunks" / "ab" / "cd" / "abcd1111.tmp", "x");          // GogGui przerwany w zapisie
        write(source() / "exchange" / "plan.tmp", "x");                          // `exchange/` nietknięty
        write(source() / "products" / "100" / "11.json", record("complete"));    // posiadana, kompletna
        write(source() / "products" / "200" / "22.json", record("incomplete"));  // posiadana, niekompletna
        write(source() / "products" / "300" / "33.json", record("complete"));    // nieposiadana
        REQUIRE(infra::migrate(db, infra::server_migrations()).has_value());
        add_root("gog", source());
        infra::GogAccount acc;
        acc.state = es::api::GogAccountState::connected;
        REQUIRE(infra::GogStore(db).put(acc).has_value());
        for (const char* pid : {"100", "200"}) {
            auto g = db.prepare("INSERT INTO gog_products(product_id, kind, owned) VALUES(?1, 'game', 1)");
            REQUIRE(g->bind_text(1, pid).has_value());
            REQUIRE(g->step().has_value());
        }
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    ~Fixture() {
        adopt.reset();  // zwalnia es-server.lock przed usunięciem katalogu
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    [[nodiscard]] fs::path source() const { return dir / "lib" / "_depots"; }
    [[nodiscard]] fs::path target() const { return dir / "data" / "store" / "gog"; }

    std::int64_t add_root(std::string_view kind, const fs::path& path) {
        auto s = db.prepare("INSERT INTO library_roots(kind, path, created_at) VALUES(?1, ?2, 1)");
        REQUIRE(s->bind_text(1, kind).has_value());
        REQUIRE(s->bind_text(2, utf8(path)).has_value());
        REQUIRE(s->step().has_value());
        return db.last_insert_rowid();
    }

    gog_adopt::GogAdopt& make(std::wstring exe = L"nie-ma-takiego-GOGManager.exe") {
        adopt.emplace(db, jobs, gog_adopt::AdoptConfig{target(), "srv-1", std::move(exe)},
                      [] { return 1000; });
        executor.on(es::api::ServerJobKind::gog_adopt, [this](app::JobContext& c) { return adopt->step(c); });
        return *adopt;
    }

    void run() { REQUIRE(executor.run_one(2000).value().has_value()); }

    std::string root_path() {
        auto s = db.prepare("SELECT path FROM library_roots WHERE id = 1");
        REQUIRE(s->step().value());
        return s->column_text(0);
    }

    fs::path dir;
    infra::Database db = infra::Database::open_memory().value();
    infra::JobStore jobs{db};
    app::JobExecutor executor{jobs};
    std::optional<gog_adopt::GogAdopt> adopt;
};

}  // namespace

TEST_CASE("GogAdopt: pelne przejecie - znacznik, blokada, sprzatanie, gry w kolejce, koniec",
          "[fast][gog_adopt]") {
    Fixture f;
    auto& a = f.make();
    CHECK(a.status().error() == ErrorCode::not_found);
    CHECK(a.ingest_allowed());

    const auto started = a.start({1}, "local:test");
    REQUIRE(started.has_value());
    CHECK(started->state == ServerJobState::queued);
    CHECK_FALSE(started->phase.has_value());
    CHECK(started->root == utf8(f.source()));
    CHECK_FALSE(a.ingest_allowed());

    f.run();
    const auto s = a.status().value();
    CHECK(s.phase == GogAdoptPhase::done);
    {
        const auto j = f.jobs.list(std::nullopt, es::api::ServerJobKind::gog_adopt, 1).value().at(0);
        CHECK(j.progress_phase == "indexing");  // postęp: etap 5 z 5
        CHECK(j.progress_done == 4);
        CHECK(j.progress_total == 5);
    }
    CHECK(s.state == ServerJobState::completed);
    CHECK(s.root == utf8(f.target()));
    CHECK(s.counts.products_total == 3);
    CHECK(s.counts.incomplete == 1);
    CHECK(s.counts.skipped == 1);
    CHECK(s.counts.imported == 0);
    CHECK_FALSE(fs::exists(f.target() / "chunks" / "ab" / "cd" / "abcd1111.tmp"));
    CHECK(fs::exists(f.target() / "exchange" / "plan.tmp"));
    // `gog_check` tylko dla posiadanych gier; dalej zwykłe pobieranie z chunkami z dysku.
    const auto checks = f.jobs.list(std::nullopt, es::api::ServerJobKind::gog_check, 10).value();
    REQUIRE(checks.size() == 2);
    CHECK(((checks[0].target == "100" && checks[1].target == "200") ||
           (checks[0].target == "200" && checks[1].target == "100")));
    auto adopted = f.db.prepare("SELECT adopted_at FROM library_roots WHERE id = 1");
    REQUIRE(adopted->step().value());
    CHECK(adopted->column_int(0) == 2000);
    CHECK_FALSE(fs::exists(f.source()));
    CHECK(read(f.target() / "chunks" / "ab" / "cd" / "abcd0000") == "chunk");
    CHECK(read(f.target() / "archive.json.goggui") == kGogGui);
    CHECK(read(f.target() / "archive.json") ==
          R"({"format":"es-server-gog-store","server_id":"srv-1","version":1})");
    CHECK(f.root_path() == utf8(f.target()));
    CHECK_FALSE(infra::ExclusiveLock::open(f.target() / "es-server.lock").has_value());  // serwer trzyma
    CHECK(a.ingest_allowed());
    CHECK(a.start({1}, "local:test").error() == ErrorCode::conflict);
}

TEST_CASE("GogAdopt: bez konta GOG staje w indexing, po polaczeniu ponowienie konczy", "[fast][gog_adopt]") {
    Fixture f;
    auto& a = f.make();
    REQUIRE(infra::GogStore(f.db).put(infra::GogAccount{}).has_value());  // odłączone
    REQUIRE(a.start({1}, "t").has_value());
    f.run();
    auto s = a.status().value();
    CHECK(s.state == ServerJobState::failed);
    CHECK(s.phase == GogAdoptPhase::indexing);
    CHECK(s.error == std::string(gog_adopt::GogAdopt::kNoGog));
    CHECK_FALSE(a.ingest_allowed());

    infra::GogAccount acc;
    acc.state = es::api::GogAccountState::connected;
    REQUIRE(infra::GogStore(f.db).put(acc).has_value());
    REQUIRE(a.start({1}, "t").has_value());
    f.run();
    s = a.status().value();
    CHECK(s.phase == GogAdoptPhase::done);
    CHECK(s.counts.products_total == 3);
}

TEST_CASE("GogAdopt: odmowy przed startem", "[fast][gog_adopt]") {
    Fixture f;
    auto& a = f.make();
    CHECK(a.start({99}, "t").error() == ErrorCode::not_found);
    const auto roms = f.add_root("roms", f.dir / "roms");
    CHECK(a.start({roms}, "t").error() == ErrorCode::validation_failed);

    fs::create_directories(f.target());
    CHECK(a.start({1}, "t").error() == ErrorCode::conflict);
    fs::remove(f.target());

    write(f.source() / "archive.json", R"({"format":"inny","version":1})");
    CHECK(a.start({1}, "t").error() == ErrorCode::unsupported_format);
    write(f.source() / "archive.json", kGogGui);

    auto& running = f.make(L"es_srv_gog_adopt_tests.exe");  // „GogGui” = ten proces testu
    CHECK(running.start({1}, "t").error() == ErrorCode::conflict);
    CHECK(f.make().start({1}, "t").has_value());
}

TEST_CASE("GogAdopt: plik otwarty w zrodle wraca do marked, ponowienie konczy przejecie",
          "[fast][gog_adopt]") {
    Fixture f;
    auto& a = f.make();
    REQUIRE(a.start({1}, "t").has_value());
    {
        std::ifstream open_file(f.source() / "chunks" / "ab" / "cd" / "abcd0000");  // np. klient SMB
        REQUIRE(open_file.is_open());
        f.run();
    }
    auto s = a.status().value();
    CHECK(s.state == ServerJobState::failed);
    CHECK(s.phase == GogAdoptPhase::marked);
    REQUIRE(s.error.has_value());
    CHECK(s.error->find("zamknij programy") != std::string::npos);
    CHECK(fs::exists(f.source()));

    REQUIRE(a.start({1}, "t").has_value());  // znacznik serwera już jest: przyjęty przy ponowieniu
    f.run();
    s = a.status().value();
    CHECK(s.phase == GogAdoptPhase::done);
    CHECK(read(f.target() / "archive.json.goggui") == kGogGui);  // kopia oryginału, nie znacznika
}

TEST_CASE("GogAdopt: awaria w fazie moving - przeniesione wznawia, oba katalogi to failed",
          "[fast][gog_adopt]") {
    SECTION("cel bez zrodla: przeniesienie sie udalo") {
        Fixture f;
        auto& a = f.make();
        REQUIRE(a.start({1}, "t").has_value());
        infra::GogAdoptionStore store(f.db);
        REQUIRE(store.set_phase(GogAdoptPhase::moving).has_value());
        fs::create_directories(f.target().parent_path());
        fs::rename(f.source(), f.target());
        f.run();
        CHECK(a.status().value().phase == GogAdoptPhase::done);
        CHECK(f.root_path() == utf8(f.target()));
    }
    SECTION("oba katalogi: nic nie jest usuwane") {
        Fixture f;
        auto& a = f.make();
        REQUIRE(a.start({1}, "t").has_value());
        infra::GogAdoptionStore store(f.db);
        REQUIRE(store.set_phase(GogAdoptPhase::moving).has_value());
        fs::create_directories(f.target());
        f.run();
        const auto s = a.status().value();
        CHECK(s.state == ServerJobState::failed);
        CHECK(s.error->find("niejednoznaczny") != std::string::npos);
        CHECK(fs::exists(f.source() / "archive.json"));
        CHECK(fs::exists(f.target()));
    }
}
