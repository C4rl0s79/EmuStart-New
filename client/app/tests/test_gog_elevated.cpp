// Polecenia sesji podniesienia (5c-23): tylko allowlista przechodzi do wykonawców.
#include "es/cli/app/gog_elevated.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace es::cli::app;  // NOLINT(google-build-using-namespace)
namespace fs = std::filesystem;

namespace {

std::string ascii(std::wstring_view w) {
    std::string s;
    for (const wchar_t c : w) {
        s += static_cast<char>(c);
    }
    return s;
}

struct Spy {
    fs::path root =
        fs::temp_directory_path() / ("es-elevated-test-" + std::to_string(std::random_device{}()));
    std::vector<std::string> redists;
    std::vector<std::vector<RegValue>> regs;
    std::vector<std::string> sdbs;
    ElevatedHandlers handlers() {
        ElevatedHandlers h;
        h.redist_root = root;
        h.redist = [this](const fs::path& exe, const std::wstring& args, std::string_view id) {
            redists.push_back(std::string(id) + "|" + exe.filename().string() + "|" + ascii(args));
            return RedistOutcome{RedistOutcome::Kind::done, 3010, "podpis: Microsoft Corporation"};
        };
        h.reg = [this](const std::vector<RegValue>& values, bool, const std::vector<RegValue>&) {
            regs.push_back(values);
            return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
        };
        h.sdb = [this](const fs::path& file, const std::string& guid, bool remove) {
            sdbs.push_back(file.filename().string() + "|" + guid + (remove ? "|u" : ""));
            return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
        };
        return h;
    }
};

RegValue hklm(std::string subkey, RegType type, std::string data) {
    RegValue v;
    v.hive = RegHive::hklm;
    v.subkey = std::move(subkey);
    v.name = "Path";
    v.type = type;
    v.data = std::move(data);
    v.wow64 = true;
    return v;
}

}  // namespace

TEST_CASE("Sesja podniesienia: wartosci HKLM w obie strony, takze binarne", "[fast][client][gog][elevate]") {
    Spy spy;
    const std::vector<RegValue> values{
        hklm("Software\\Wydawca\\Gra", RegType::sz, "C:\\Gry\\Gra"),
        hklm("Software\\GOG.com\\Games\\1", RegType::binary, std::string("\0\xff", 2))};
    const std::string reply = handle_elevated_request(encode_reg_request(values, false, {}), spy.handlers());
    REQUIRE(spy.regs.size() == 1);
    CHECK(spy.regs[0] == values);
    const auto run = decode_reg_reply(reply);
    REQUIRE(run.has_value());
    CHECK(run->launched);
    CHECK(run->exit_code == 0);
}

TEST_CASE("Sesja podniesienia: wpis spoza allowlisty, zla operacja i smieci odrzucone",
          "[fast][client][gog][elevate]") {
    Spy spy;
    const auto h = spy.handlers();
    // Drzewo systemowe i HKCU w poleceniu: jedna zła wartość odrzuca całe polecenie.
    const std::vector<RegValue> bad{
        hklm("Software\\Wydawca\\Gra", RegType::sz, "x"),
        hklm("Software\\Microsoft\\Windows\\CurrentVersion\\Run", RegType::sz, "zly.exe")};
    CHECK_FALSE(decode_reg_reply(handle_elevated_request(encode_reg_request(bad, false, {}), h)).has_value());
    const std::vector<RegValue> keys{hklm("Software\\Classes\\exefile", RegType::sz, "")};
    CHECK_FALSE(decode_reg_reply(handle_elevated_request(encode_reg_request({}, true, keys), h)).has_value());
    // 5c-38: `drop_keys` tylko przy usuwaniu (`remove == true`), nie przy zapisie.
    const std::vector<RegValue> ok_keys{hklm("Software\\Wydawca\\Gra", RegType::sz, "")};
    CHECK_FALSE(
        decode_reg_reply(handle_elevated_request(encode_reg_request({}, false, ok_keys), h)).has_value());
    CHECK(spy.regs.empty());
    CHECK(decode_reg_reply(handle_elevated_request(encode_reg_request({}, true, ok_keys), h)).has_value());
    CHECK(spy.regs.size() == 1);
    CHECK_FALSE(decode_reg_reply(handle_elevated_request(R"({"op":"exec","cmd":"cmd.exe"})", h)).has_value());
    CHECK_FALSE(decode_reg_reply(handle_elevated_request("nie json", h)).has_value());
    CHECK_FALSE(
        decode_reg_reply(handle_elevated_request(R"({"op":"reg","values":[{"subkey":1}]})", h)).has_value());
}

TEST_CASE("Sesja podniesienia: redist tylko z tablicy, instalator z katalogu redist, argumenty z tablicy",
          "[fast][client][gog][elevate]") {
    Spy spy;
    fs::remove_all(spy.root);
    fs::create_directories(spy.root / "MSVC2019");
    std::ofstream(spy.root / "MSVC2019" / "vc_redist.x64.exe") << "x";
    const auto h = spy.handlers();
    const RedistOutcome ok =
        decode_redist_reply(handle_elevated_request(encode_redist_request("MSVC2019"), h));
    CHECK(ok.kind == RedistOutcome::Kind::done);
    CHECK(ok.exit_code == 3010);
    REQUIRE(spy.redists.size() == 1);
    CHECK(spy.redists[0].starts_with("MSVC2019|vc_redist.x64.exe|"));
    CHECK(spy.redists[0] != "MSVC2019|vc_redist.x64.exe|");  // ciche argumenty z tablicy klienta

    // Ścieżka w `id` (dopasowanie po początku nazwy), nieznany redist, brak instalatora: odmowa bez
    // wykonania.
    for (const char* id : {"MSVC2019\\..\\..\\x", "MSVC2019/../x", "nieznany", "", "MSVC2015"}) {
        const RedistOutcome r = decode_redist_reply(handle_elevated_request(encode_redist_request(id), h));
        CHECK(r.kind == RedistOutcome::Kind::rejected);
    }
    CHECK(spy.redists.size() == 1);
    fs::remove_all(spy.root);
}

TEST_CASE("Sesja podniesienia: odpowiedz spoza kontraktu to blad, nie sukces",
          "[fast][client][gog][elevate]") {
    CHECK(decode_redist_reply("{}").kind == RedistOutcome::Kind::failed);
    CHECK(decode_redist_reply(R"({"ok":true,"kind":"zrobione","exit":0,"note":""})").kind ==
          RedistOutcome::Kind::failed);
    CHECK(decode_redist_reply(R"({"ok":true,"kind":"done","exit":-1,"note":""})").kind ==
          RedistOutcome::Kind::failed);
    CHECK(decode_redist_reply(R"({"ok":true,"kind":"done","exit":1.5,"note":""})").kind ==
          RedistOutcome::Kind::failed);
    CHECK(decode_redist_reply(R"({"ok":true,"kind":"done","exit":999999999999,"note":""})").kind ==
          RedistOutcome::Kind::failed);
    CHECK_FALSE(decode_reg_reply(R"({"ok":true,"launched":"tak","exit":0,"error":0})").has_value());
    CHECK_FALSE(decode_reg_reply(R"({"ok":true,"launched":true,"exit":-1,"error":0})").has_value());
    CHECK_FALSE(decode_reg_reply(R"({"ok":true,"launched":true,"exit":0,"error":1.5})").has_value());
    CHECK_FALSE(decode_reg_reply(R"({"ok":true,"launched":true,"exit":0,"error":999999999999})").has_value());
}

TEST_CASE("Sesja podniesienia: nazwa potoku od klienta przechodzi sprawdzenie es-elevate",
          "[fast][client][gog][elevate]") {
    const auto token = new_pipe_token();
    REQUIRE(token.has_value());
    CHECK(valid_pipe_token(std::wstring(token->begin(), token->end())));
    CHECK_FALSE(valid_pipe_token(L"..\\..\\pipe"));
    CHECK_FALSE(valid_pipe_token(L"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
}

TEST_CASE("Sesja podniesienia 5c-35: baza zgodnosci - GUID i plik sprawdzone, usuwanie po GUID",
          "[fast][client][gog][elevate]") {
    Spy spy;
    const auto h = spy.handlers();
    const fs::path sdb = fs::temp_directory_path() / "gra" / "goggame.sdb";
    const auto ok = decode_reg_reply(
        handle_elevated_request(encode_sdb_request(sdb, "{396435CD-B11C-428D-91D1-D62966FEB7BA}", false), h));
    REQUIRE(ok.has_value());
    CHECK(ok->launched);
    REQUIRE(decode_reg_reply(handle_elevated_request(
                                 encode_sdb_request({}, "396435cd-b11c-428d-91d1-d62966feb7ba", true), h))
                .has_value());
    REQUIRE(spy.sdbs.size() == 2);
    CHECK(spy.sdbs[0] == "goggame.sdb|{396435cd-b11c-428d-91d1-d62966feb7ba}");
    CHECK(spy.sdbs[1] == "|{396435cd-b11c-428d-91d1-d62966feb7ba}|u");
    // Zły GUID (także z wstrzyknięciem argumentu), ścieżka względna, inne rozszerzenie: odmowa bez wykonania.
    for (const std::string& req :
         {encode_sdb_request(sdb, "{396435cd-b11c-428d-91d1-d62966feb7ba} -p x", false),
          encode_sdb_request(sdb, "", true),
          encode_sdb_request("gra/goggame.sdb", "{396435cd-b11c-428d-91d1-d62966feb7ba}", false),
          encode_sdb_request(fs::temp_directory_path() / "zly.exe", "{396435cd-b11c-428d-91d1-d62966feb7ba}",
                             false),
          std::string(R"({"op":"sdb","file":"x","guid":"{396435cd-b11c-428d-91d1-d62966feb7ba}"})")}) {
        CHECK_FALSE(decode_reg_reply(handle_elevated_request(req, h)).has_value());
    }
    CHECK(spy.sdbs.size() == 2);
}
