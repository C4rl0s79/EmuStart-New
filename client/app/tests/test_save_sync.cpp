// 6c-2: synchronizacja zapisów gier przeciw prawdziwemu es-server; dwa komputery to dwa foldery i dwie bazy.
#include "server_fixture.hpp"

#include "es/cli/app/emu_session.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;
using app::SaveChoice;
using Names = std::vector<std::string>;

namespace {

const app::SaveGame kGame{"konto_alice", "retroarch", "snes9x_libretro", "snes_0011223344556677"};

struct Computer {
    fs::path root;
    es::db::Database db;
    app::SaveSync sync;

    Computer(Fixture& f, app::Session& session, const std::string& name)
        : root(f.dir.path / name),
          db(infra::open_client_db(f.dir.path / (name + ".sqlite")).value()),
          sync(session, db) {}

    [[nodiscard]] fs::path dir() const { return app::SaveSync::dir_of(root, kGame); }
    // `minute` = czas pliku; większy = nowszy.
    void put(const std::string& name, const std::string& text, int minute = 0) const {
        const fs::path file = dir() / name;
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
        fs::last_write_time(file, std::chrono::clock_cast<std::chrono::file_clock>(
                                      std::chrono::sys_days{std::chrono::year{2026} / 12 / 1} +
                                      std::chrono::minutes(minute)));
    }
    [[nodiscard]] std::map<std::string, std::string> files() const {
        std::map<std::string, std::string> out;
        for (const auto& e : fs::recursive_directory_iterator(dir())) {
            if (e.is_regular_file()) {
                std::ifstream in(e.path(), std::ios::binary);
                out[e.path().lexically_relative(dir()).generic_string()] =
                    std::string(std::istreambuf_iterator<char>(in), {});
            }
        }
        return out;
    }
    std::optional<app::SaveConflict> run(SaveChoice choice = SaveChoice::ask) {
        auto r = sync.sync(root, kGame, choice, {});
        INFO("sync: " << (r ? std::string("ok") : r.error().message));
        REQUIRE(r.has_value());
        return *r;
    }
    [[nodiscard]] int backups() const {
        const fs::path all = root / "saves" / kGame.account / ".kopie";
        return fs::exists(all)
                   ? static_cast<int>(std::count_if(fs::recursive_directory_iterator(all), {},
                                                    [](const auto& e) { return e.is_regular_file(); }))
                   : 0;
    }
};

api::SaveFile file(const std::string& name, char content, std::int64_t mtime = 0) {
    return {name, 1, mtime, {std::string(64, content)}};
}

}  // namespace

TEST_CASE("6c-2: zapis idzie na drugi komputer i wraca, bez zmian nic sie nie dzieje", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    const std::string big(static_cast<std::size_t>(api::kSaveChunk) + 100, 'x');  // dwa kawałki
    a.put("gra.srm", "poziom 1");
    a.put("karty/Zażółć.ps2", big);
    a.put("states/gra.state", "stan");
    a.put("states/.przed-gra/gra.state", "straz");  // gra przerwana awarią: oba stany zostają
    const fs::path foreign = f.dir.path / "obce";
    fs::create_directories(foreign);
    std::ofstream(foreign / "plik.txt") << "cudzy";
    const std::string cmd =
        "mklink /J \"" + (a.dir() / "obce").string() + "\" \"" + foreign.string() + "\" >nul";
    REQUIRE(std::system(cmd.c_str()) == 0);  // NOLINT(cert-env33-c): test tworzy junction narzędziem systemu
    CHECK_FALSE(a.run());
    CHECK_FALSE(b.run());
    CHECK(b.files() == std::map<std::string, std::string>{{"gra.srm", "poziom 1"},
                                                          {"karty/Zażółć.ps2", big},
                                                          {"states/gra.state", "straz"},
                                                          {"states/gra.state1", "stan"}});
    CHECK(b.backups() == 0);

    b.put("gra.srm", "poziom 2", 5);
    fs::remove(b.dir() / "karty" / fs::path(u8"Zażółć.ps2"));
    CHECK_FALSE(b.run());
    CHECK_FALSE(a.run());
    CHECK(a.files().at("gra.srm") == "poziom 2");
    CHECK_FALSE(a.files().contains("karty/Zażółć.ps2"));
    CHECK(a.backups() == 2);  // obie wersje sprzed podmiany

    // Pusty folder (nowa instalacja z tą samą bazą) nie kasuje niczego na serwerze.
    fs::remove_all(a.dir());
    CHECK_FALSE(a.run());
    CHECK(a.files().at("gra.srm") == "poziom 2");
    CHECK(a.files().at("states/gra.state") == "straz");
}

TEST_CASE("6c-2: zapisy zmienione w dwoch miejscach - gracz wybiera, druga wersja w kopii",
          "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "wspolny");
    CHECK_FALSE(a.run());
    CHECK_FALSE(b.run());
    a.put("gra.srm", "z a", 1);
    CHECK_FALSE(a.run());
    b.put("gra.srm", "z b", 2);
    const auto conflict = b.run();
    REQUIRE(conflict);
    CHECK(conflict->local_at > 0);
    CHECK(conflict->server_at > 0);
    CHECK(conflict->device == "Laptop");
    CHECK(b.files().at("gra.srm") == "z b");                              // samo pytanie niczego nie zmienia
    CHECK(b.sync.catch_up(b.root, kGame.account, {}).value().left == 1);  // w tle też nie

    CHECK_FALSE(b.run(SaveChoice::remote));
    CHECK(b.files().at("gra.srm") == "z a");
    CHECK(b.backups() == 1);

    b.put("gra.srm", "znowu b", 3);
    CHECK_FALSE(b.run());
    a.put("gra.srm", "znowu a", 4);
    REQUIRE(a.run());
    CHECK_FALSE(a.run(SaveChoice::local));
    CHECK_FALSE(b.run());
    CHECK(b.files().at("gra.srm") == "znowu a");
}

TEST_CASE("6c-2: stany z dwoch miejsc sumuja sie, usuniety nie wraca", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("states/gra.state", "zero");
    a.put("states/gra.state1", "jeden");
    CHECK_FALSE(a.run());
    CHECK_FALSE(b.run());
    fs::remove(a.dir() / "states/gra.state");
    a.put("states/gra.state2", "dwa a", 1);
    a.put("states/gra.state2.png", "obraz a", 1);
    CHECK_FALSE(a.run());
    b.put("states/gra.state2", "dwa b", 2);
    CHECK_FALSE(b.run());
    const std::map<std::string, std::string> sum{{"states/gra.state1", "jeden"},
                                                 {"states/gra.state2", "dwa b"},
                                                 {"states/gra.state3", "dwa a"},
                                                 {"states/gra.state3.png", "obraz a"}};
    CHECK(b.files() == sum);
    CHECK_FALSE(a.run());
    CHECK(a.files() == sum);
}

TEST_CASE("6c-2: zaleglosci w tle, tylko zmienione gry", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    a.put("gra.srm", "sprzed synchronizacji");
    CHECK(a.sync.catch_up(a.root, kGame.account, {}).value().done == 1);
    CHECK(a.sync.catch_up(a.root, kGame.account, {}).value().done == 0);
    a.put("gra.srm", "bez polaczenia", 1);
    CHECK(a.sync.catch_up(a.root, kGame.account, {}).value().done == 1);
    CHECK(a.sync.catch_up(a.root, "konto_inne", {}).value().done == 0);
    Computer b(f, session, "b");
    CHECK_FALSE(b.run());
    CHECK(b.files().at("gra.srm") == "bez polaczenia");
}

TEST_CASE("8-82: serwer, ktory zgubil pliki zapisow, dostaje je przy nastepnym uruchomieniu",
          "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    a.put("gra.srm", "poziom 5");
    CHECK_FALSE(a.run());
    const auto stored = [&f] {
        std::vector<fs::path> out;
        for (const auto& e : fs::recursive_directory_iterator(f.dir.path / "server" / "saves")) {
            if (e.is_regular_file()) {
                out.push_back(e.path());
            }
        }
        return out;
    };
    const auto before = stored();
    REQUIRE(before.size() == 1);
    REQUIRE(fs::remove(before.front()));

    app::SaveSync next(session, a.db);  // klient uruchomiony ponownie, zapis bez zmian
    CHECK(next.catch_up(a.root, kGame.account, {}).value().done == 0);
    CHECK(stored() == before);
    Computer b(f, session, "b");
    CHECK_FALSE(b.run());
    CHECK(b.files().at("gra.srm") == "poziom 5");
}

TEST_CASE("6c-2: nazwy, ktorych Windows nie zapisze, nie ruszaja folderu gry", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    const std::string sha = es::crypto::to_hex(es::crypto::sha256(std::string_view("x")));
    std::int64_t base = 0;
    // Stany w paczce zapisów nadpisałyby stany gracza bez kopii.
    for (const Names& names : {Names{"NUL.srm"}, Names{"karty/com1"}, Names{"Ż.srm", "ż.srm"},
                               Names{"States/gra.state"}, Names{".przed-gra/gra.state"}}) {
        api::SaveCommit c{{kGame.family, kGame.core, 1, api::SaveKind::saves}, base, {}};
        for (const std::string& n : names) {
            c.files.push_back({n, 1, 1, {sha}});
        }
        const auto commit = [&] {
            return api::parse_save_commit_result(
                       session.send({bhttp::verb::post, "/api/v1/me/saves/" + kGame.key, api::to_json(c), {}})
                           .value()
                           .body())
                .value();
        };
        if (!commit().missing.empty()) {
            net::Request put{bhttp::verb::put, "/api/v1/me/save-chunks/" + sha, "x", {}};
            put.content_type = "application/octet-stream";
            REQUIRE(session.send(put).value().result_int() == 204);
        }
        base = std::max(base, commit().version);
        const auto r = a.sync.sync(a.root, kGame, SaveChoice::ask, {});
        INFO(names.front());
        REQUIRE_FALSE(r);
        CHECK(r.error().code == app::ClientErrc::protocol);
        CHECK_FALSE(fs::exists(a.dir()));
    }
}

TEST_CASE("6c-3b: pliki systemowe WHDLoad nie sa zapisem gry", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    a.put("WHDLoad/C/WHDLoad", "program");
    a.put("WHDSaves/Gra/wynik", "100");
    // Paczka sprzed zmiany: serwer ma oba pliki.
    const std::string sha = es::crypto::to_hex(es::crypto::sha256(std::string_view("x")));
    const api::SaveCommit old{{kGame.family, kGame.core, 1, api::SaveKind::saves},
                              0,
                              {{"WHDLoad/C/WHDLoad", 1, 1, {sha}}, {"WHDSaves/Gra/wynik", 1, 1, {sha}}}};
    const auto commit = [&] {
        return session.send({bhttp::verb::post, "/api/v1/me/saves/" + kGame.key, api::to_json(old), {}});
    };
    REQUIRE(commit().value().result_int() == 200);
    net::Request put{bhttp::verb::put, "/api/v1/me/save-chunks/" + sha, "x", {}};
    put.content_type = "application/octet-stream";
    REQUIRE(session.send(put).value().result_int() == 204);
    REQUIRE(commit().value().result_int() == 200);

    Computer b(f, session, "b");
    CHECK_FALSE(b.run());
    CHECK(b.files() == std::map<std::string, std::string>{{"WHDSaves/Gra/wynik", "x"}});
    REQUIRE(a.run());
    CHECK_FALSE(a.run(SaveChoice::local));
    CHECK(a.files().contains("WHDLoad/C/WHDLoad"));  // na dysku zostaje, tylko nie jest wysyłany
    CHECK_FALSE(b.run());
    CHECK(b.files() == std::map<std::string, std::string>{{"WHDSaves/Gra/wynik", "100"}});
}

TEST_CASE("6c-3b: paczka z samymi plikami WHDLoad nie zastepuje zapisow gracza", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    a.put("WHDSaves/Gra/wynik", "100");
    const std::string sha = es::crypto::to_hex(es::crypto::sha256(std::string_view("x")));
    net::Request put{bhttp::verb::put, "/api/v1/me/save-chunks/" + sha, "x", {}};
    put.content_type = "application/octet-stream";
    const api::SaveCommit old{
        {kGame.family, kGame.core, 1, api::SaveKind::saves}, 0, {{"WHDLoad/C/WHDLoad", 1, 1, {sha}}}};
    const auto commit = [&] {
        return session.send({bhttp::verb::post, "/api/v1/me/saves/" + kGame.key, api::to_json(old), {}});
    };
    REQUIRE(commit().value().result_int() == 200);
    REQUIRE(session.send(put).value().result_int() == 204);
    REQUIRE(commit().value().result_int() == 200);

    CHECK_FALSE(a.run());  // bez pytania
    CHECK(a.files() == std::map<std::string, std::string>{{"WHDSaves/Gra/wynik", "100"}});
    CHECK(a.backups() == 0);
    Computer b(f, session, "b");
    CHECK_FALSE(b.run());
    CHECK(b.files() == a.files());
}

TEST_CASE("6c-2: wolny numer stanu w kazdym emulatorze", "[fast][client]") {
    const auto older_goes_to = [](const std::string& name, const Names& also = {}) {
        std::vector<api::SaveFile> mine{file(name, 'a', 2)};
        for (const std::string& n : also) {
            mine.push_back(file(n, 'c'));
        }
        const auto picks = app::merge_states({}, mine, {file(name, 'b', 1)});
        const auto it = std::ranges::find(picks, false, &app::SavePick::mine);
        CHECK(std::ranges::contains(picks, app::SavePick{name, true, name}));
        return it != picks.end() ? it->name : std::string();
    };
    CHECK(older_goes_to("Gra (USA).state") == "Gra (USA).state1");
    CHECK(older_goes_to("Gra.state2", {"Gra.state7"}) == "Gra.state8");
    CHECK(older_goes_to("Gra.state.auto").empty());
    CHECK(older_goes_to("SLUS-20312 (AB12CD34).01.p2s") == "SLUS-20312 (AB12CD34).02.p2s");
    CHECK(older_goes_to("SLUS-01324_1.sav", {"SLUS-01324_2.sav"}) == "SLUS-01324_3.sav");
    CHECK(older_goes_to("SLUS-01324_resume.sav").empty());
}

TEST_CASE("6c-2: serwer z przywroconej kopii nie cofa postepu ani nie kasuje stanow", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "poziom 1");
    a.put("states/gra.state", "stary");
    CHECK_FALSE(a.run());
    // `b` zna nowszą wersję, której przywrócony serwer już nie ma.
    b.put("gra.srm", "poziom 9", 9);
    b.put("states/gra.state1", "nowy", 9);
    const auto known = [](const std::string& name, const std::string& text) {
        return api::to_json(api::SaveFiles{{{name,
                                             static_cast<std::int64_t>(text.size()),
                                             9,
                                             {es::crypto::to_hex(es::crypto::sha256(text))}}}});
    };
    for (const auto& [kind, json] : {std::pair{"saves", known("gra.srm", "poziom 9")},
                                     std::pair{"states", known("gra.state1", "nowy")}}) {
        auto s = b.db.prepare(
            "INSERT INTO save_sync(account, game, family, core, slot, kind, version, files_json) "
            "VALUES(?1, ?2, ?3, ?4, 1, ?5, 9000000000000000, ?6)");
        REQUIRE(s.has_value());
        REQUIRE((s->bind_text(1, kGame.account) && s->bind_text(2, kGame.key) &&
                 s->bind_text(3, kGame.family) && s->bind_text(4, kGame.core) && s->bind_text(5, kind) &&
                 s->bind_text(6, json)));
        REQUIRE(s->step().has_value());
    }
    REQUIRE(b.run());  // pytanie zamiast cichego cofnięcia
    CHECK(b.files().at("gra.srm") == "poziom 9");
    CHECK_FALSE(b.run(SaveChoice::local));
    CHECK(b.files() == std::map<std::string, std::string>{{"gra.srm", "poziom 9"},
                                                          {"states/gra.state", "stary"},
                                                          {"states/gra.state1", "nowy"}});
}

TEST_CASE("6c-2: zwykle podmiany nie wypieraja jedynej kopii odrzuconego zapisu", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "z a");
    CHECK_FALSE(a.run());
    b.put("gra.srm", "odrzucony", 1);
    CHECK_FALSE(b.run(SaveChoice::remote));
    for (int i = 2; i < 10; ++i) {
        a.put("gra.srm", "gra " + std::to_string(i), i);
        CHECK_FALSE(a.run());
        CHECK_FALSE(b.run());
    }
    CHECK(b.files().at("gra.srm") == "gra 9");
    CHECK(b.backups() == 6);  // pięć zwykłych i jedyna
    bool kept = false;
    for (const auto& e : fs::recursive_directory_iterator(b.root / "saves" / kGame.account / ".kopie")) {
        if (e.is_regular_file()) {
            std::ifstream in(e.path(), std::ios::binary);
            kept = kept || std::string(std::istreambuf_iterator<char>(in), {}) == "odrzucony";
        }
    }
    CHECK(kept);
}

TEST_CASE("6c-3: slot wspolny dla urzadzen, kazdy ma osobne zapisy", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "slot 1");
    CHECK_FALSE(a.run());
    CHECK(a.sync.active_slot(kGame.account, kGame.key).value() == 1);
    REQUIRE(a.sync.choose_slot(kGame.account, kGame.key, 2).has_value());
    CHECK(b.sync.active_slot(kGame.account, kGame.key).value() == 2);

    app::SaveGame second = kGame;
    second.slot = 2;
    const fs::path there = app::SaveSync::dir_of(a.root, second);
    CHECK(there != a.dir());
    fs::create_directories(there);
    std::ofstream(there / "gra.srm", std::ios::binary) << "slot 2";
    REQUIRE(a.sync.sync(a.root, second, SaveChoice::ask, {}).has_value());
    REQUIRE(b.sync.sync(b.root, second, SaveChoice::ask, {}).has_value());
    CHECK_FALSE(b.run());
    CHECK(b.files().at("gra.srm") == "slot 1");
    CHECK(fs::file_size(app::SaveSync::dir_of(b.root, second) / "gra.srm") == 6);
    CHECK(a.files() == std::map<std::string, std::string>{{"gra.srm", "slot 1"}});
}

TEST_CASE("A4: nowsze zapisy przychodza z serwera same, tylko dla gier z tego urzadzenia", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    const auto pull = [](Computer& c, bool idle = true) {
        return c.sync.pull(c.root, kGame.account, [idle] { return idle; }).value();
    };
    a.put("gra.srm", "1");
    CHECK_FALSE(a.run());
    CHECK(pull(b) == 0);  // tej gry tu nie ma
    CHECK_FALSE(fs::exists(b.dir()));
    CHECK_FALSE(b.run());

    a.put("gra.srm", "nowszy", 5);
    a.put("states/gra.state.auto", "stan", 5);
    CHECK_FALSE(a.run());
    CHECK(pull(b, false) == 0);  // trwa gra
    CHECK(b.files().at("gra.srm") == "1");
    CHECK(pull(b) == 1);
    CHECK(b.files() ==
          std::map<std::string, std::string>{{"gra.srm", "nowszy"}, {"states/gra.state.auto", "stan"}});
    CHECK(pull(b) == 0);
    CHECK(pull(a) == 0);  // własne zmiany

    a.put("gra.srm", "tablet", 6);
    CHECK_FALSE(a.run());
    b.put("gra.srm", "komputer", 7);
    CHECK(pull(b) == 0);
    CHECK(b.files().at("gra.srm") == "komputer");
    CHECK(b.run().has_value());  // wybór przy uruchomieniu gry
}

TEST_CASE("A4: wymiana w tle nie wchodzi w gre", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "1");
    a.put("states/gra.state.auto", "auto");
    CHECK_FALSE(a.run());
    CHECK_FALSE(b.run());
    a.put("gra.srm", "2", 5);
    CHECK_FALSE(a.run());

    // Gra nie dostaje blokady między pytaniem, czy coś działa, a końcem wymiany.
    std::recursive_mutex* const mutex = app::SaveSync::exclusive().mutex();
    bool taken = false;
    const auto idle = [&] {
        std::thread game([&] {
            if (const std::unique_lock lock(*mutex, std::try_to_lock); lock) {
                taken = true;
            }
        });
        game.join();
        return true;
    };
    CHECK(b.sync.pull(b.root, kGame.account, idle, kGame.key).value() == 0);  // jej pliki są otwarte
    CHECK(b.files().at("gra.srm") == "1");
    Computer c(f, session, "c");
    c.put("gra.srm", "1");
    CHECK(c.sync.pull(c.root, kGame.account, idle).has_value());
    CHECK_FALSE(taken);

    // Zajęty plik: bez powtarzania od razu, a nowsza wersja i tak przychodzi.
    const auto free = [] { return true; };
    CHECK_FALSE(b.run());
    a.put("gra.srm", "3", 6);
    CHECK_FALSE(a.run());
    {
        const std::ifstream busy(b.dir() / "gra.srm", std::ios::binary);
        CHECK(b.sync.pull(b.root, kGame.account, free).value() == 0);
    }
    CHECK(b.sync.pull(b.root, kGame.account, free).value() == 0);
    CHECK(b.files().at("gra.srm") == "2");
    a.put("gra.srm", "4", 7);
    CHECK_FALSE(a.run());
    CHECK(b.sync.pull(b.root, kGame.account, free).value() == 1);
    CHECK(b.files().at("gra.srm") == "4");

    // Po przerwanej grze autozapis podmieniony na jej czas nie trafia na serwer.
    b.put("states/gra.state1", "stary", 1);
    REQUIRE(app::begin_chosen_state(b.dir() / "states", "gra.state1").has_value());
    CHECK(b.files().at("states/gra.state.auto") == "stary");
    CHECK_FALSE(b.run());
    CHECK(b.files().at("states/gra.state.auto") == "auto");
    CHECK_FALSE(a.run());
    CHECK(a.files().at("states/gra.state.auto") == "auto");
}

TEST_CASE("A4: lista zapisow pobiera wszystkie miejsca z serwera, a konflikt zostawia graczowi",
          "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("gra.srm", "tablet");
    a.put("states/gra.state.auto", "stan");
    CHECK_FALSE(a.run());
    app::SaveGame third = kGame;
    third.slot = 3;
    const auto there = [&](const Computer& c) { return app::SaveSync::dir_of(c.root, third) / "gra.srm"; };
    fs::create_directories(there(a).parent_path());
    std::ofstream(there(a), std::ios::binary) << "miejsce 3";
    REQUIRE(a.sync.sync(a.root, third, SaveChoice::ask, {}).has_value());

    b.sync.refresh(b.root, kGame);
    CHECK(b.files() ==
          std::map<std::string, std::string>{{"gra.srm", "tablet"}, {"states/gra.state.auto", "stan"}});
    CHECK(fs::file_size(there(b)) == 9);

    a.put("gra.srm", "tablet 2", 5);
    CHECK_FALSE(a.run());
    b.put("gra.srm", "komputer", 6);
    b.sync.refresh(b.root, kGame);
    CHECK(b.files().at("gra.srm") == "komputer");
    CHECK(b.run().has_value());  // przy grze nadal jest pytanie
    a.sync.refresh(a.root, kGame);
    CHECK(a.files().at("gra.srm") == "tablet 2");
}

TEST_CASE("8-116: odpowiedz na starszy wybor miejsca nie zastepuje nowszego", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    REQUIRE(a.sync.choose_slot(kGame.account, kGame.key, 2).has_value());
    // Drugi wątek wybiera miejsce 3 tuż przed zapisaniem odpowiedzi serwera na wybór 1.
    REQUIRE(
        a.db.execute("CREATE TEMP TRIGGER drugi BEFORE INSERT ON save_slot WHEN NEW.pending = 0 BEGIN "
                     "UPDATE main.save_slot SET slot = 3, at = NEW.at + 1, pending = 1; END"));
    REQUIRE(a.sync.choose_slot(kGame.account, kGame.key, 1).has_value());
    REQUIRE(a.db.execute("DROP TRIGGER drugi"));
    CHECK(a.sync.active_slot(kGame.account, kGame.key).value() == 3);
    CHECK(a.db.query_text("SELECT slot || ':' || pending FROM save_slot").value() ==
          std::optional<std::string>("3:0"));
}

TEST_CASE("8-118: wybor miejsca przy spieszacym zegarze nie zostaje niewyslany", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    REQUIRE(a.sync.choose_slot(kGame.account, kGame.key, 3).has_value());
    REQUIRE(a.db.execute("UPDATE save_slot SET at = at + 600000"));  // następny wybór: 10 minut w przyszłości
    REQUIRE(a.sync.choose_slot(kGame.account, kGame.key, 2).has_value());
    CHECK(a.db.query_text("SELECT slot || ':' || pending FROM save_slot").value() ==
          std::optional<std::string>("2:0"));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));  // wybór na drugim urządzeniu jest późniejszy
    REQUIRE(b.sync.choose_slot(kGame.account, kGame.key, 1).has_value());
    CHECK(a.sync.active_slot(kGame.account, kGame.key).value() == 1);
}

TEST_CASE("6c-3: poprzednia wersja wraca, a obecna zostaje w historii", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    a.put("gra.srm", "poziom 1");
    CHECK_FALSE(a.run());
    a.put("gra.srm", "poziom 2!", 5);
    CHECK_FALSE(a.run());
    auto old = a.sync.versions(kGame).value();
    REQUIRE(old.size() == 1);
    a.put("gra.srm", "poziom 3!!", 9);  // jeszcze niewysłany: też nie może przepaść
    REQUIRE(a.sync.restore_version(a.root, kGame, old[0].kind, old[0].version.id, {}).has_value());
    CHECK(a.files().at("gra.srm") == "poziom 1");
    CHECK(a.sync.versions(kGame).value().size() == 3);
    Computer b(f, session, "b");
    CHECK_FALSE(b.run());
    CHECK(b.files().at("gra.srm") == "poziom 1");
}

TEST_CASE("6c-3: usuniety ostatni stan nie wraca, pusty folder bez znaku tak", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Computer a(f, session, "a");
    Computer b(f, session, "b");
    a.put("states/gra.state", "stan");
    CHECK_FALSE(a.run());
    CHECK_FALSE(b.run());

    fs::remove(a.dir() / "states" / "gra.state");  // bez polecenia gracza
    CHECK_FALSE(a.run());
    CHECK(a.files().contains("states/gra.state"));

    fs::remove(a.dir() / "states" / "gra.state");
    app::SaveSync::mark_emptied(a.dir() / "states");
    CHECK(a.sync.catch_up(a.root, kGame.account, {}).value().done == 1);  // także po powrocie sieci
    CHECK(a.files().empty());
    CHECK_FALSE(fs::exists(a.dir() / "states" / ".oprozniony"));
    CHECK_FALSE(a.run());
    CHECK(a.files().empty());
    CHECK_FALSE(b.run());
    CHECK(b.files().empty());

    // Inne urządzenie dodało stan: usunięcie dotyczy tylko znanych.
    b.put("states/gra.state1", "jeden");
    CHECK_FALSE(b.run());
    CHECK_FALSE(a.run());
    b.put("states/gra.state2", "dwa", 5);
    CHECK_FALSE(b.run());
    fs::remove(a.dir() / "states" / "gra.state1");
    app::SaveSync::mark_emptied(a.dir() / "states");
    CHECK_FALSE(a.run());
    CHECK(a.files() == std::map<std::string, std::string>{{"states/gra.state2", "dwa"}});
}
