// Nagłe wyłączenie serwera (7-23): znacznik pracy, wykrycie uszkodzenia, przywrócenie sprawnej kopii.
#include "temp_dir.hpp"

#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/db_recovery.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

using namespace es::srv::infra;
using es::srv::infra::testing::TempDir;
namespace fs = std::filesystem;

namespace {

constexpr std::int64_t kNoon = 1'798'027'200'000;

void write(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Env {
    TempDir dir;
    fs::path db = dir.path() / "server.sqlite";
    fs::path backups = dir.path() / "backup";

    void put(const char* value) const {
        auto d = open_and_migrate(db).value();
        auto s = d.prepare("INSERT OR REPLACE INTO settings(key, value) VALUES('proba', ?1)").value();
        REQUIRE(s.bind_text(1, value).has_value());
        REQUIRE(s.step().has_value());
    }
    [[nodiscard]] std::string value() const {
        auto d = open_and_migrate(db).value();
        return d.query_text("SELECT value FROM settings WHERE key = 'proba'").value().value_or("");
    }
    [[nodiscard]] std::size_t set_aside() const {
        return static_cast<std::size_t>(
            std::count_if(fs::directory_iterator(dir.path()), fs::directory_iterator{}, [](const auto& f) {
                return f.path().filename().string().starts_with("server.sqlite.uszkodzona-");
            }));
    }
};

}  // namespace

TEST_CASE("Znacznik pracy: znika po dobrym zamknieciu, zostaje po naglym, jeden serwer naraz",
          "[fast][infra][recovery]") {
    const TempDir dir;
    {
        auto m = RunMarker::acquire(dir.path());
        REQUIRE(m.has_value());
        CHECK_FALSE(m->unclean());
        CHECK_FALSE(RunMarker::acquire(dir.path()).has_value());
    }
    write(dir.path() / "serwer-pracuje", "");
    {
        const auto m = RunMarker::acquire(dir.path());
        REQUIRE(m.has_value());
        CHECK(m->unclean());
    }
    auto again = RunMarker::acquire(dir.path());  // bez `data_ok` baza nadal czeka na sprawdzenie
    REQUIRE(again.has_value());
    CHECK(again->unclean());
    again->data_ok();
    {
        const RunMarker last = std::move(*again);
    }
    CHECK(fs::is_empty(dir.path()));
}

TEST_CASE("Uszkodzona baza: wykryta, a z kopii wraca najnowsza sprawna", "[fast][infra][recovery]") {
    const Env e;
    e.put("dobra");
    REQUIRE(make_backup({e.db, {}, e.backups}, kNoon).has_value());
    e.put("nowsza");
    CHECK_FALSE(database_damage(e.db, true).value().has_value());
    CHECK_FALSE(database_damage(e.db, false).value().has_value());

    // Zera w środku pliku, jak po nieskończonym zapisie: nagłówek jest dobry, szkodę widzi pełny przegląd.
    std::string bytes = read(e.db);
    REQUIRE(bytes.size() > 40'960);
    std::fill(bytes.begin() + 8192, bytes.end() - 4096, '\0');
    write(e.db, bytes);
    CHECK(database_damage(e.db, true).value().has_value());

    write(e.backups / "emustart-20261224-120000Z.zip", "urwany plik");  // nowsza kopia, ale zepsuta
    CHECK(stage_backup(e.backups, e.db) == "emustart-20261223-120000Z.zip");
    CHECK(read(e.db) == bytes);  // samo szukanie niczego nie podmienia
    REQUIRE(restore_staged_backup(e.db).has_value());
    CHECK(e.value() == "dobra");
    CHECK(e.set_aside() >= 1);
}

TEST_CASE("Przywracanie przerwane zanikiem pradu konczy nastepny start", "[fast][infra][recovery]") {
    const Env e;
    e.put("dobra");
    REQUIRE(make_backup({e.db, {}, e.backups}, kNoon).has_value());
    write(e.db, "uszkodzona");
    write(e.db.native() + L"-wal", "obcy dziennik");
    REQUIRE(stage_backup(e.backups, e.db).has_value());
    fs::rename(e.db.native() + L".kopia.tmp", e.db.native() + L".przywracana");  // tu zabrakło prądu
    REQUIRE(finish_restore(e.db).has_value());
    CHECK_FALSE(fs::exists(e.db.native() + L"-wal"));
    CHECK(e.set_aside() == 2);
    CHECK(e.value() == "dobra");
    CHECK(finish_restore(e.db).has_value());  // nic nie trwa: bez zmian
    CHECK(e.set_aside() == 2);
}

TEST_CASE("Uszkodzona baza bez sprawnej kopii: nic nie zostaje obok", "[fast][infra][recovery]") {
    const Env e;
    write(e.db, std::string(8192, 'x'));
    CHECK(database_damage(e.db, false).value().has_value());
    CHECK_FALSE(stage_backup(e.backups, e.db).has_value());
    CHECK(std::distance(fs::directory_iterator(e.dir.path()), {}) == 1);
}
