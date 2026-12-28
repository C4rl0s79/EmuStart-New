// Kopie zapasowe bazy serwera (6b-17): spójna kopia przy otwartej bazie, dostarczanie, porządki, wątek.
#include "temp_dir.hpp"

#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

using namespace es::srv::infra;
using es::srv::infra::testing::TempDir;
namespace fs = std::filesystem;

namespace {

constexpr std::int64_t kNoon = 1'798'027'200'000;  // 2026-12-23 12:00:00 UTC
constexpr std::int64_t kDay = 86'400'000;

void write(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

template <class F>
bool eventually(F&& f) {
    for (int i = 0; i < 1000; ++i) {
        if (f()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

struct Env {
    TempDir dir;
    BackupSource source{dir.path() / "server.sqlite", dir.path() / "es-server.json", dir.path() / "backup"};
    fs::path folder = dir.path() / "chmura";
    Database db = open_and_migrate(source.db_file).value();

    Env() {
        fs::create_directories(folder);
        write(source.config_file, "{}");
        REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('proba', 'jest')").has_value());
    }
};

}  // namespace

TEST_CASE("Kopia: nazwa niesie czas UTC, cudze pliki nie sa kopiami", "[fast][infra][backup]") {
    CHECK(backup_time("emustart-20261223-120000Z.zip") == kNoon);
    for (const char* name :
         {"server.zip", "emustart-20261223-120000Z.zip.tmp", "emustart-20261323-120000Z.zip",
          "emustart-20261223-250000Z.zip", "emustart-2026122a-120000Z.zip", ""}) {
        CHECK_FALSE(backup_time(name).has_value());
    }
}

TEST_CASE("Kopia: otwarta baza trafia w calosci do archiwum, bez plikow tymczasowych",
          "[fast][infra][backup]") {
    Env e;
    const auto file = make_backup(e.source, kNoon);
    INFO((file ? std::string("ok") : file.error()));
    REQUIRE(file.has_value());
    CHECK(file->filename() == "emustart-20261223-120000Z.zip");
    CHECK(std::distance(fs::directory_iterator(e.source.local_dir), {}) == 1);
    const std::string zip = read(*file);
    CHECK(zip.find("server.sqlite") != std::string::npos);
    CHECK(zip.find("es-server.json") != std::string::npos);
    // Serwer pisze dalej do tej samej bazy.
    CHECK(e.db.execute("DELETE FROM settings WHERE key = 'proba'").has_value());
}

TEST_CASE("Kopia: brak bazy i przerwanie to blad bez smieci", "[fast][infra][backup]") {
    Env e;
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(make_backup(e.source, kNoon, stop.get_token()).has_value());
    write(e.dir.path() / "zla.sqlite", std::string(8192, 'x'));
    e.source.db_file = e.dir.path() / "zla.sqlite";
    CHECK_FALSE(make_backup(e.source, kNoon).has_value());
    CHECK(fs::is_empty(e.source.local_dir));
}

TEST_CASE("Kopia: folder niedostepny - czeka lokalnie, potem dostarczona; zostaje siedem",
          "[fast][infra][backup]") {
    Env e;
    fs::create_directories(e.source.local_dir);
    const auto name = [](int day) { return "emustart-202612" + std::to_string(day) + "-120000Z.zip"; };
    for (int day = 10; day < 19; ++day) {
        write(e.source.local_dir / name(day), "kopia " + std::to_string(day));
    }
    const fs::path away = e.dir.path() / "nie-ma";
    CHECK_FALSE(deliver_backups(e.source.local_dir, away).has_value());
    CHECK(list_backups(e.source.local_dir).size() == 9);  // nic nie ginie przed dostarczeniem
    CHECK_FALSE(fs::exists(away));

    write(e.folder / "server.zip", "plik uzytkownika");
    REQUIRE(deliver_backups(e.source.local_dir, e.folder).has_value());
    const auto there = list_backups(e.folder);
    REQUIRE(there.size() == kBackupsKept);
    CHECK(there.front() == name(18));
    CHECK(there.back() == name(12));
    CHECK(read(e.folder / name(18)) == "kopia 18");
    CHECK(read(e.folder / "server.zip") == "plik uzytkownika");
    CHECK(list_backups(e.source.local_dir) == there);
    // Ten sam folder co lokalny: tylko porządki.
    CHECK(deliver_backups(e.source.local_dir, e.source.local_dir).has_value());
    CHECK(list_backups(e.source.local_dir).size() == kBackupsKept);
}

TEST_CASE("Kopia: zapisy graczy ida do folderu uzytkownika, zbedne po 30 dniach znikaja",
          "[fast][infra][backup]") {
    Env e;
    e.source.saves_dir = e.dir.path() / "saves";
    e.source.saves_name = "zapisy-0011";
    const auto rel = [](char c) { return fs::path("1") / std::string(2, c) / std::string(64, c); };
    const auto add = [&](char c) {
        fs::create_directories((e.source.saves_dir / rel(c)).parent_path());
        write(e.source.saves_dir / rel(c), std::string("zapis ") + c);
        auto s = e.db.prepare("INSERT INTO save_chunks(user_id, sha256, size, used_at) VALUES(1, ?1, 7, 1)");
        REQUIRE((s && s->bind_text(1, std::string(64, c)) && s->step()));
    };
    REQUIRE(e.db.execute("INSERT INTO users(id, login, pw_hash, role, created_at) "
                         "VALUES(1, 'ala', 'x', 'user', 1)")
                .has_value());
    add('a');
    add('b');
    const fs::path to = e.folder / e.source.saves_name;
    REQUIRE(mirror_saves(e.source, to).has_value());
    CHECK(read(to / rel('a')) == "zapis a");
    CHECK(read(to / rel('b')) == "zapis b");

    // Plik obcięty albo zgubiony na serwerze zostaje w kopii. Cudze pliki zostają.
    write(e.source.saves_dir / rel('a'), "");
    REQUIRE(mirror_saves(e.source, to).has_value());
    CHECK(read(to / rel('a')) == "zapis a");
    fs::remove(e.source.saves_dir / rel('a'));
    write(to / "notatka.txt", "moje");
    REQUIRE(e.db.execute("DELETE FROM save_chunks WHERE sha256 LIKE 'b%'").has_value());
    REQUIRE(mirror_saves(e.source, to).has_value());
    CHECK(read(to / rel('a')) == "zapis a");
    CHECK(read(to / "notatka.txt") == "moje");

    // Nieznany bazie czeka 30 dni od oznaczenia; baza, która znów go zna, zdejmuje znak.
    const fs::path mark((to / rel('b')).native() + L".zbedny");
    const auto old = fs::file_time_type::clock::now() - std::chrono::days(31);
    CHECK(read(to / rel('b')) == "zapis b");
    REQUIRE(fs::exists(mark));
    fs::last_write_time(mark, old);
    add('b');
    REQUIRE(mirror_saves(e.source, to).has_value());
    CHECK_FALSE(fs::exists(mark));
    REQUIRE(e.db.execute("DELETE FROM save_chunks WHERE sha256 LIKE 'b%'").has_value());
    REQUIRE(mirror_saves(e.source, to).has_value());
    fs::last_write_time(mark, old);
    REQUIRE(mirror_saves(e.source, to).has_value());
    CHECK_FALSE(fs::exists(to / rel('b')));
    CHECK_FALSE(fs::exists(mark));

    // Plik, którego nie da się skopiować, nie zatrzymuje pozostałych.
    add('c');
    add('d');
    fs::create_directories(to / rel('c') / "zajete");
    CHECK_FALSE(mirror_saves(e.source, to).has_value());
    CHECK(read(to / rel('d')) == "zapis d");
    fs::remove_all(to / rel('c'));

    // Wątek dostarcza zapisy razem z kopią bazy.
    fs::remove_all(to);
    write(e.source.saves_dir / rel('a'), "zapis a");
    DbBackup backup(e.source, e.folder, [] { return kNoon; },
                    {.first = std::chrono::milliseconds(1),
                     .every = std::chrono::milliseconds(20),
                     .retry = std::chrono::milliseconds(20)});
    CHECK(eventually([&] { return fs::exists(to / rel('a')) && !backup.status().running; }));
    CHECK_FALSE(backup.status().error.has_value());
}

TEST_CASE("Kopia: watek robi kopie raz na dobe, na zadanie i dostarcza po zmianie folderu",
          "[fast][infra][backup]") {
    Env e;
    std::atomic<std::int64_t> now{kNoon};
    DbBackup backup(e.source, std::nullopt, [&now] { return now.load(); },
                    {.first = std::chrono::milliseconds(1),
                     .every = std::chrono::milliseconds(20),
                     .retry = std::chrono::milliseconds(20)});
    REQUIRE(eventually([&] { return backup.status().copies.size() == 1 && !backup.status().running; }));
    CHECK_FALSE(backup.status().copies[0].delivered);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(backup.status().copies.size() == 1);  // przed upływem doby nic nowego

    backup.set_folder(e.folder);
    CHECK(eventually([&] { return backup.status().copies.at(0).delivered; }));
    now = kNoon + 1000;
    backup.request();
    CHECK(backup.status().running);
    CHECK(eventually([&] { return backup.status().copies.size() == 2; }));
    now = kNoon + 2 * kDay;
    CHECK(eventually([&] { return backup.status().copies.size() == 3; }));
    CHECK_FALSE(backup.status().error.has_value());

    backup.set_folder(e.dir.path() / "nie-ma");
    CHECK(eventually([&] { return backup.status().error.has_value(); }));
}
