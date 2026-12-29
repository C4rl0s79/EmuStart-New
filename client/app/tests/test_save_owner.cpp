// 8-85: folder zapisów według serwera i konta, przejęcie starego `konto_<login>`.
#include "server_fixture.hpp"

#include "es/cli/app/save_owner.hpp"
#include "es/cli/app/save_sync.hpp"
#include "es/cli/infra/accounts.hpp"
#include "es/cli/infra/client_db.hpp"

#include <chrono>
#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

const app::SaveOwner kFirst{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1, "alice"};
const app::SaveOwner kSecond{"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 1, "alice"};
const std::string kSave = "retroarch/snes9x_libretro/snes_0011223344556677/gra.srm";

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : "(brak)";
}

struct Old {
    Dir dir;
    fs::path root = dir.path / "klient";
    es::db::Database db = infra::open_client_db(dir.path / "client.sqlite").value();
    Old() {
        put(root / "saves/konto_alice" / kSave, "postep");
        put(root / "data/zapisy-gog/123.json", R"({"account":"konto_alice","files":{}})");
        put(root / "data/ustawienia-emulatorow/ares-stable/ostatnia-gra.json",
            R"({"account":"konto_alice","files":{}})");
        REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('save_account', 'alice')").has_value());
        REQUIRE(
            db.execute("INSERT INTO save_sync(account, game, family, core, slot, kind, version, files_json) "
                       "VALUES('konto_alice','g','retroarch','c',1,'saves',3,'[]')")
                .has_value());
        REQUIRE(db.execute("INSERT INTO save_slot(account, game, slot, at, pending) "
                           "VALUES('konto_alice','g',2,5,1)")
                    .has_value());
    }
    [[nodiscard]] std::string owner_of(const char* file) const { return text(root / "data" / file); }
    app::ClientResult<std::string> own(const app::SaveOwner& who, bool may_move = true) {
        return app::own_save_folder(db, root, who, may_move, {});
    }
};

}  // namespace

TEST_CASE("8-85: stary folder jest kopiowany do folderu gracza i zostaje jako kopia", "[fast][client]") {
    Old c;
    CHECK(app::known_save_folder(c.db, c.root).value() == "konto_alice");  // bez połączenia jak dotąd
    CHECK(c.own(kFirst, false).value() == "konto_alice");                  // gra jeszcze trwa
    CHECK_FALSE(fs::exists(c.root / "saves" / app::save_folder(kFirst)));
    const auto when = fs::last_write_time(c.root / "saves/konto_alice" / kSave) - std::chrono::hours(5);
    fs::last_write_time(c.root / "saves/konto_alice" / kSave, when);

    const std::string mine = c.own(kFirst).value();
    CHECK(mine == "gracz_aaaaaaaaaaaaaaaa_1");
    CHECK(text(c.root / "saves" / mine / kSave) == "postep");
    CHECK(fs::last_write_time(c.root / "saves" / mine / kSave) == when);
    CHECK(text(c.root / "saves/konto_alice" / kSave) == "postep");
    CHECK(app::known_save_folder(c.db, c.root).value() == mine);
    CHECK(c.db.query_text("SELECT group_concat(account) FROM save_sync").value() == mine);
    CHECK(c.db.query_text("SELECT account || slot || pending FROM save_slot").value() == mine + "21");
    CHECK(c.owner_of("zapisy-gog/123.json").contains(mine));
    CHECK(c.owner_of("ustawienia-emulatorow/ares-stable/ostatnia-gra.json").contains(mine));
    // Drugi raz nic nie kopiuje.
    put(c.root / "saves" / mine / kSave, "dalej");
    CHECK(c.own(kFirst).value() == mine);
    CHECK(text(c.root / "saves" / mine / kSave) == "dalej");
}

TEST_CASE("8-85: ten sam login na drugim serwerze nie dostaje cudzych zapisow", "[fast][client]") {
    Old c;
    const std::string first = c.own(kFirst).value();
    // Drugi gracz na tym samym komputerze, też sprzed 8-85.
    infra::AccountStore accounts(c.db, c.root / "data");
    fs::create_directories(c.root / "data");
    REQUIRE(accounts.create().has_value());
    CHECK(app::known_save_folder(c.db, c.root).value().empty());
    REQUIRE(c.db.execute("INSERT OR REPLACE INTO settings(key, value) VALUES('save_account', 'alice')")
                .has_value());
    const std::string second = c.own(kSecond).value();
    CHECK(second != first);
    CHECK_FALSE(fs::exists(c.root / "saves" / second));
    CHECK(c.db.query_text("SELECT group_concat(account) FROM save_sync").value() == first);
    REQUIRE(accounts.activate(1).has_value());
    CHECK(app::known_save_folder(c.db, c.root).value() == first);
}

TEST_CASE("8-85: zmiana serwera nie przenosi zapisow, a powrot je zastaje", "[fast][client]") {
    Old c;
    infra::LibraryCache cache(c.db);
    const std::string first = c.own(kFirst).value();
    REQUIRE(cache.forget().has_value());
    CHECK(app::known_save_folder(c.db, c.root).value().empty());
    CHECK_FALSE(fs::exists(c.root / "saves" / c.own(kSecond).value()));
    REQUIRE(cache.forget().has_value());
    CHECK(c.own(kFirst).value() == first);
    CHECK(text(c.root / "saves" / first / kSave) == "postep");
    CHECK(c.db.query_text("SELECT version FROM save_sync").value() == "3");
}

TEST_CASE("8-85: zmiana serwera przed przejeciem zostawia stary folder na dysku", "[fast][client]") {
    Old c;
    REQUIRE(infra::LibraryCache(c.db).forget().has_value());
    CHECK_FALSE(fs::exists(c.root / "saves" / c.own(kSecond).value()));
    CHECK(text(c.root / "saves/konto_alice" / kSave) == "postep");
    CHECK(c.db.query_text("SELECT count(*) FROM save_sync").value() == "0");
}

TEST_CASE("8-85: nieudane kopiowanie zostawia stary folder, przerwane zaczyna sie od nowa",
          "[fast][client]") {
    Old c;
    const std::string mine = app::save_folder(kFirst);
    {
        std::ofstream busy(c.root / "saves" / (mine + ".tmp"));  // zajęta nazwa kopii
        CHECK_FALSE(c.own(kFirst).has_value());
    }
    CHECK(app::known_save_folder(c.db, c.root).value() == "konto_alice");
    CHECK(c.owner_of("zapisy-gog/123.json").contains("konto_alice"));
    CHECK_FALSE(fs::exists(c.root / "saves" / mine));
    // Program zniknął po skopiowaniu, a przed zapisem w bazie; potem gracz grał bez połączenia.
    put(c.root / "saves" / mine / kSave, "stara kopia");
    put(c.root / "saves/konto_alice" / kSave, "nowszy postep");
    CHECK(c.own(kFirst).value() == mine);
    CHECK(text(c.root / "saves" / mine / kSave) == "nowszy postep");
}

TEST_CASE("8-85: drugi gracz tego samego konta zastaje nowszy postep, nie stara kopie", "[fast][client]") {
    Old c;
    const std::string mine = c.own(kFirst).value();
    put(c.root / "saves" / mine / kSave, "dalej");
    fs::create_directories(c.root / "data");
    REQUIRE(infra::AccountStore(c.db, c.root / "data").create().has_value());
    REQUIRE(c.db.execute("INSERT OR REPLACE INTO settings(key, value) VALUES('save_account', 'alice')")
                .has_value());
    CHECK(c.own(kFirst).value() == mine);
    CHECK(text(c.root / "saves" / mine / kSave) == "dalej");
}

TEST_CASE("8-85: przejecie przerwane przed zapisem w bazie wraca w calosci do starego folderu",
          "[fast][client]") {
    Old c;
    const std::string mine = app::save_folder(kFirst);
    put(c.root / "saves" / mine / kSave, "wczesniejsze");
    REQUIRE(c.db.execute("CREATE TRIGGER pelny BEFORE UPDATE ON accounts BEGIN SELECT RAISE(ABORT, 'x'); END")
                .has_value());
    CHECK_FALSE(c.own(kFirst).has_value());
    CHECK(text(c.root / "saves" / mine / kSave) == "wczesniejsze");  // odsunięty folder wrócił
    CHECK(c.owner_of("zapisy-gog/123.json").contains("konto_alice"));

    // Zanik prądu: dzienniki już nowe, baza jeszcze stara, a gracz gra bez połączenia.
    put(c.root / "data/zapisy-gog/123.json", R"({"account":")" + mine + R"(","files":{}})");
    CHECK(app::known_save_folder(c.db, c.root).value() == "konto_alice");
    CHECK(c.owner_of("zapisy-gog/123.json").contains("konto_alice"));
}

TEST_CASE("8-85: dwa serwery, jeden login, jeden komputer - zapisy sie nie mieszaja", "[fast][client]") {
    Fixture a;
    Fixture b;
    const Dir pc;
    auto db = infra::open_client_db(pc.path / "client.sqlite").value();
    const auto play = [&](Fixture& f, const std::string& save) {
        app::Session session(enrolled(f), quick());
        REQUIRE_OK(session.access_token());
        app::SaveSync sync(session, db);
        const auto folder = app::own_save_folder(
            db, pc.path, {session.identity().server_id, session.user_id(), session.login()}, true, {});
        REQUIRE_OK(folder);
        const app::SaveGame game{*folder, "retroarch", "snes9x_libretro", "snes_0011223344556677"};
        const fs::path file = app::SaveSync::dir_of(pc.path, game) / "gra.srm";
        const std::string before = text(file);
        if (!save.empty()) {
            put(file, save);
        }
        REQUIRE_OK(sync.sync(pc.path, game, app::SaveChoice::ask, {}));
        return before;
    };
    CHECK(play(a, "zapis z serwera a") == "(brak)");
    CHECK(play(b, "") == "(brak)");
    CHECK(open_server_db(b).query_text("SELECT count(*) FROM save_versions").value() == "0");
    CHECK(play(a, "") == "zapis z serwera a");
}
