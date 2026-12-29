#include "server_fixture.hpp"

#include "es/cli/app/achievements.hpp"
#include "es/cli/app/emu_session.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>

namespace app = es::cli::app;
namespace fs = std::filesystem;
namespace net = es::net;
using es::storage::SecretStore;
using es::storage::SecretValue;

namespace {

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

TEST_CASE("7-16: logowanie zapisuje token, nigdy hasla, a blad zostawia poprzednie konto", "[fast][client]") {
    const es_cli_test::Dir t;
    auto keys = SecretStore::open(t.path / "keys.bin").value();
    unsigned status = 200;
    std::string body = R"({"Success":true,"User":"Gracz","Token":"tokentokentoken"})";
    int calls = 0;
    const app::ArtSend send = [&](const net::PublicRequest& r) -> net::NetResult<net::Response> {
        ++calls;
        CHECK(r.url == "https://retroachievements.org/dorequest.php");
        CHECK(r.method == boost::beast::http::verb::post);
        CHECK(r.body == "r=login2&u=gracz&p=tajne%26haslo");
        if (status == 0) {
            return std::unexpected(net::NetError{});
        }
        net::Response res;
        res.result(status);
        res.body() = body;
        return res;
    };
    const auto log_in = [&](std::string_view user, std::string_view password) {
        const auto found = app::ra_check(user, password, send);
        return !found                       ? found.error()
               : app::ra_save(keys, *found) ? app::KeyCheck::saved
                                            : app::KeyCheck::not_saved;
    };
    const auto login = [&] { return log_in("gracz", "tajne&haslo"); };
    CHECK(login() == app::KeyCheck::saved);
    CHECK(app::ra_account(keys)->user == "Gracz");
    CHECK(app::ra_account(keys)->token.reveal() == "tokentokentoken");

    status = 401;
    body = R"({"Success":false,"Error":"Invalid user/password combination."})";
    CHECK(login() == app::KeyCheck::rejected);
    status = 503;
    body = "<html>";
    CHECK(login() == app::KeyCheck::unavailable);
    status = 0;
    CHECK(login() == app::KeyCheck::unavailable);
    status = 200;
    body = R"({"Success":true,"User":"Zly\nwiersz","Token":"abc"})";
    CHECK(login() == app::KeyCheck::unavailable);
    CHECK(app::ra_account(keys)->user == "Gracz");
    CHECK(calls == 5);
    CHECK(log_in("a\nb", "x") == app::KeyCheck::malformed);
    CHECK(log_in("gracz", "") == app::KeyCheck::malformed);
    CHECK(calls == 5);

    CHECK(app::ra_logout(keys));
    CHECK_FALSE(app::ra_account(keys).has_value());
}

TEST_CASE("7-16: token DuckStation zgodny z EmustartNXT", "[fast][client]") {
    CHECK(app::duckstation_token("0123456789abcdef", "Gracz") == "6semcXarcZ4UGjYnOGjIFw==");
    CHECK(app::duckstation_token("krotki", "Gracz") == "6c2/ybWodaLfnBVB1VW6pw==");
    CHECK(app::duckstation_plain_token("6c2/ybWodaLfnBVB1VW6pw==", "Gracz") == "krotki");
    CHECK(app::duckstation_plain_token("6c2/ybWodaLfnBVB1VW6pw==", "Inny").empty());
    CHECK(app::duckstation_plain_token("zwykly", "Gracz").empty());
}

TEST_CASE("7-16: konto w emulatorze tylko na czas gry, wpisy gracza wracaja", "[fast][client]") {
    const es_cli_test::Dir t;
    const fs::path emus = t.path / "emulators";
    write(emus / "pcsx2" / "stable" / "inis" / "PCSX2.ini",
          "[Achievements]\nEnabled = true\nUsername = Moje\n");
    write(emus / "pcsx2" / "stable" / "inis" / "secrets.ini", "[Achievements]\nToken = mojtoken\n");
    write(emus / "duckstation" / "stable" / "settings.ini",
          "[Cheevos]\nUsername = Gracz\nToken = " + app::duckstation_token("krotki", "Gracz") + "\n");
    write(emus / "retroarch" / "nightly" / "retroarch.cfg",
          "cheevos_username = \"Ra\"\ncheevos_token = \"ratoken\"\n");
    write(emus / "dolphin" / "stable" / "User" / "Config" / "Dolphin.ini", "[Core]\n");

    const auto found = app::ra_found(emus);
    REQUIRE(found.size() == 3);
    CHECK(found[0].family == "retroarch");
    CHECK(found[0].account.token.reveal() == "ratoken");
    CHECK(found[1].account.token.reveal() == "krotki");
    CHECK(found[2].account.user == "Moje");
    CHECK(found[2].account.token.reveal() == "mojtoken");

    const app::RaAccount account{.user = "Nowe", .token = SecretValue("nowytoken"), .hardcore = false};
    for (const char* family : {"pcsx2", "duckstation", "dolphin"}) {
        const auto files = app::ra_session(family, emus / family / "stable", account, 1);
        REQUIRE_FALSE(files.empty());
        std::map<fs::path, app::IniValues> before;
        for (const auto& [file, values] : files) {
            before[file] = app::read_ini_values(file, values).value();
        }
        REQUIRE(app::begin_emu_session(t.path, files).has_value());
        for (const auto& [file, values] : files) {
            CHECK(app::read_ini_values(file, values).value() == values);
        }
        // Koniec gry albo następny start po awarii: to samo przywrócenie z dziennika.
        REQUIRE(app::end_emu_session(t.path).has_value());
        for (const auto& [file, values] : before) {
            CHECK(app::read_ini_values(file, values).value() == values);
        }
    }
    CHECK(app::ra_found(emus).size() == 3);
    // Zajęty plik (PCSX2.ini) nie zatrzymuje sprzątania tokenu w drugim i zostaje w dzienniku.
    const auto files = app::ra_session("pcsx2", emus / "pcsx2" / "stable", account, 1);
    const fs::path ini = emus / "pcsx2" / "stable" / "inis" / "PCSX2.ini";
    REQUIRE(app::begin_emu_session(t.path, files).has_value());
    fs::rename(ini, t.path / "obok.ini");
    fs::create_directory(ini);
    CHECK_FALSE(app::end_emu_session(t.path).has_value());
    CHECK(read(ini.parent_path() / "secrets.ini").contains("mojtoken"));
    fs::remove(ini);
    fs::rename(t.path / "obok.ini", ini);
    REQUIRE(app::end_emu_session(t.path).has_value());
    CHECK(read(ini).contains("Username = Moje"));
    // Po awarii klienta token nie zostaje w folderze roboczym RetroArcha.
    const fs::path work = t.path / "gra";
    REQUIRE(app::begin_retroarch_session(emus / "retroarch" / "nightly", work).has_value());
    write(work / "retroarch_append.cfg", "cheevos_token = \"nowytoken\"\n");
    app::discard_retroarch_session(work);
    CHECK(fs::is_empty(work));
    CHECK(app::ra_session("mgba", emus, account, 1).empty());
    CHECK(app::ra_retroarch(account).at("cheevos_hardcore_mode_enable") == "false");
}
