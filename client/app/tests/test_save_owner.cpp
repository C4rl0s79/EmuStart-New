// A4-7: czytelny folder `konto_<login>`, przeniesienie wcześniejszego `gracz_*`.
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
const std::string kOldFolder = "gracz_aaaaaaaaaaaaaaaa_1";
const std::string kSave = "retroarch/snes9x_libretro/snes_0011223344556677/gra.srm";

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), {}) : "(brak)";
}

struct Legacy {
    Dir dir;
    fs::path root = dir.path / "klient";
    es::db::Database db = infra::open_client_db(dir.path / "client.sqlite").value();
    Legacy() {
        put(root / "saves" / kOldFolder / kSave, "postep");
        put(root / "data/zapisy-gog/123.json", R"({"account":"gracz_aaaaaaaaaaaaaaaa_1","files":{}})");
        put(root / "data/ustawienia-emulatorow/ares-stable/ostatnia-gra.json",
            R"({"account":"gracz_aaaaaaaaaaaaaaaa_1","files":{}})");
        REQUIRE(
            db.execute("UPDATE accounts SET saves = 'gracz_aaaaaaaaaaaaaaaa_1' WHERE id = 1").has_value());
        REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('save_account', 'alice')").has_value());
        REQUIRE(
            db.execute("INSERT INTO save_sync(account, game, family, core, slot, kind, version, files_json) "
                       "VALUES('gracz_aaaaaaaaaaaaaaaa_1','g','retroarch','c',1,'saves',3,'[]')")
                .has_value());
        REQUIRE(db.execute("INSERT INTO save_slot(account, game, slot, at, pending) "
                           "VALUES('gracz_aaaaaaaaaaaaaaaa_1','g',2,5,1)")
                    .has_value());
    }
    [[nodiscard]] std::string owner_of(const char* file) const { return text(root / "data" / file); }
    app::ClientResult<std::string> own(const app::SaveOwner& who, bool may_move = true) {
        return app::own_save_folder(db, root, who, may_move, {});
    }
};

}  // namespace

TEST_CASE("A4-7: save_folder zwraca czytelna nazwe konto_<login>", "[fast][client]") {
    CHECK(app::save_folder(kFirst) == "konto_alice");
    CHECK(app::save_folder({"", 0, "jan.kowalski"}) == "konto_jan~kowalski");
}

TEST_CASE("A4-7: folder gracz_* jest kopiowany do konto_<login> i zostaje jako kopia", "[fast][client]") {
    Legacy c;
    CHECK(app::known_save_folder(c.db, c.root).value() == kOldFolder);
    CHECK(c.own(kFirst, false).value() == kOldFolder);  // gra jeszcze trwa
    CHECK_FALSE(fs::exists(c.root / "saves/konto_alice"));
    const auto when = fs::last_write_time(c.root / "saves" / kOldFolder / kSave) - std::chrono::hours(5);
    fs::last_write_time(c.root / "saves" / kOldFolder / kSave, when);

    const std::string mine = c.own(kFirst).value();
    CHECK(mine == "konto_alice");
    CHECK(text(c.root / "saves/konto_alice" / kSave) == "postep");
    CHECK(fs::last_write_time(c.root / "saves/konto_alice" / kSave) == when);
    CHECK(text(c.root / "saves" / kOldFolder / kSave) == "postep");
    CHECK(app::known_save_folder(c.db, c.root).value() == "konto_alice");
    CHECK(c.db.query_text("SELECT group_concat(account) FROM save_sync").value() == "konto_alice");
    CHECK(c.db.query_text("SELECT account || slot || pending FROM save_slot").value() == "konto_alice21");
    CHECK(c.owner_of("zapisy-gog/123.json").contains("konto_alice"));
    CHECK(c.owner_of("ustawienia-emulatorow/ares-stable/ostatnia-gra.json").contains("konto_alice"));
    // Drugi raz nic nie kopiuje.
    put(c.root / "saves/konto_alice" / kSave, "dalej");
    CHECK(c.own(kFirst).value() == "konto_alice");
    CHECK(text(c.root / "saves/konto_alice" / kSave) == "dalej");
}

TEST_CASE("A4-7: nieudane kopiowanie zostawia stary folder, przerwane zaczyna sie od nowa",
          "[fast][client]") {
    Legacy c;
    const std::string mine = app::save_folder(kFirst);
    {
        std::ofstream busy(c.root / "saves" / (mine + ".tmp"));  // zajęta nazwa kopii
        CHECK_FALSE(c.own(kFirst).has_value());
    }
    CHECK(app::known_save_folder(c.db, c.root).value() == kOldFolder);
    CHECK(c.owner_of("zapisy-gog/123.json").contains(kOldFolder));
    CHECK_FALSE(fs::exists(c.root / "saves" / mine));
    put(c.root / "saves" / mine / kSave, "stara kopia");
    put(c.root / "saves" / kOldFolder / kSave, "nowszy postep");
    CHECK(c.own(kFirst).value() == mine);
    CHECK(text(c.root / "saves" / mine / kSave) == "nowszy postep");
}

TEST_CASE("A4-7: przejecie przerwane przed zapisem w bazie wraca w calosci do starego folderu",
          "[fast][client]") {
    Legacy c;
    const std::string mine = app::save_folder(kFirst);
    put(c.root / "saves" / mine / kSave, "wczesniejsze");
    REQUIRE(c.db.execute("CREATE TRIGGER pelny BEFORE UPDATE ON accounts BEGIN SELECT RAISE(ABORT, 'x'); END")
                .has_value());
    CHECK_FALSE(c.own(kFirst).has_value());
    CHECK(text(c.root / "saves" / mine / kSave) == "wczesniejsze");
}
