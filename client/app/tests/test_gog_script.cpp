// Skrypt gry GOG jako kroki (ADR 0010): akcje z allowlisty, warunki, symbole, foldery, klucze rejestru, plik
// .reg.
#include "es/cli/app/gog_script.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::cli::app;
namespace fs = std::filesystem;

namespace {

ScriptFolders folders() {
    ScriptFolders f;
    f.app = R"(D:\Gry\Gra)";
    f.documents = R"(C:\Users\u\Documents)";
    f.app_data = R"(C:\Users\u\AppData\Roaming)";
    f.local_app_data = R"(C:\Users\u\AppData\Local)";
    f.saved_games = R"(C:\Users\u\Saved Games)";
    f.program_data = R"(C:\ProgramData)";
    f.profile = R"(C:\Users\u)";
    f.user_name = "u";
    return f;
}

std::string script(const std::string& actions) {
    return R"({"actions":[)" + actions + "]}";
}

std::vector<ScriptStep> plan(const std::string& actions) {
    auto r = plan_script(script(actions), folders(), "1207658924");
    REQUIRE(r.has_value());
    return *r;
}

bool rejected(const std::string& actions) {
    return !plan_script(script(actions), folders(), "1207658924").has_value();
}

}  // namespace

TEST_CASE("GOG skrypt: akcje z allowlisty, symbole i warunki", "[fast][client][gog]") {
    const auto steps = plan(R"(
        {"install":{"action":"supportData","arguments":{"source":"{supportDir}/app/dosbox.conf","target":"{app}","type":"file"}}},
        {"install":{"action":"supportData","arguments":{"target":"{app}/cloud_saves","type":"folder"}}},
        {"install":{"action":"setIni","arguments":{"filename":"{userdocs}/My Games/Gra/gra.ini","section":"Path","keyName":"Dir","keyValue":"{app}"}}},
        {"install":{"action":"saveToFile","arguments":{"filename":"{app}/fsgame.ltx","text":"$app$ = {app}\\ {{x}}"}}},
        {"install":{"action":"savePath","arguments":{"savePath":"{app}/SAVE"}}},
        {"install":{"action":"Execute","arguments":{"executable":"{app}/setup.exe"}}},
        {"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini","section":"s","keyName":"k","keyValue":"v"}},"conditions":["onLanguageChange"]},
        {"install":{"action":"setIni","arguments":{"filename":"{app}/b.ini","section":"s","keyName":"k","keyValue":"v","conditions":"onlyOnce"}}}
    )");
    REQUIRE(steps.size() == 8);
    CHECK(steps[0].kind == ScriptStep::Kind::copy);
    CHECK(steps[0].source == fs::path(R"(D:\Gry\Gra\__support\app\dosbox.conf)"));
    CHECK(steps[0].target == fs::path(R"(D:\Gry\Gra)"));
    CHECK(steps[1].kind == ScriptStep::Kind::make_folder);
    CHECK(steps[2].kind == ScriptStep::Kind::set_ini);
    CHECK(steps[2].target == fs::path(R"(C:\Users\u\Documents\My Games\Gra\gra.ini)"));
    CHECK(steps[2].value == R"(D:\Gry\Gra)");
    CHECK(steps[3].value == R"($app$ = D:\Gry\Gra\ {x})");
    CHECK(steps[4].kind == ScriptStep::Kind::save_path);
    CHECK(steps[5].kind == ScriptStep::Kind::execute);  // Execute: program z katalogu gry (5c-35)
    CHECK(steps[6].kind == ScriptStep::Kind::skipped);
    CHECK(steps[7].kind == ScriptStep::Kind::set_ini);
    REQUIRE_FALSE(steps[7].once.empty());
    const auto again = plan_script(
        script(
            R"({"install":{"action":"setIni","arguments":{"filename":"{app}/b.ini","section":"s","keyName":"k","keyValue":"v","conditions":"onlyOnce"}}})"),
        folders(), "1207658924", "", {steps[7].once});
    REQUIRE(again.has_value());
    CHECK(again->front().kind == ScriptStep::Kind::skipped);
}

TEST_CASE("GOG skrypt: akcje dla innego jezyka pominiete", "[fast][client][gog]") {
    const std::string acts = R"(
        {"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini","section":"s","keyName":"k","keyValue":"all"}},"languages":["*"]},
        {"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini","section":"s","keyName":"k","keyValue":"en"}},"languages":["en-US"]},
        {"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini","section":"s","keyName":"k","keyValue":"de"}},"languages":["de-DE"]},
        {"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini","section":"s","keyName":"k","keyValue":"x"}}}
    )";
    const auto values = [&](const std::string& lang) {
        std::vector<std::string> out;
        for (const auto& s : plan_script(script(acts), folders(), "1", lang).value()) {
            out.push_back(s.kind == ScriptStep::Kind::skipped ? "-" : s.value);
        }
        return out;
    };
    CHECK(values("de-DE") == std::vector<std::string>{"all", "-", "de", "x"});
    CHECK(values("de") == std::vector<std::string>{"all", "-", "de", "x"});
    CHECK(values("") == std::vector<std::string>{"all", "en", "-", "x"});  // bez wyboru: angielski
}

TEST_CASE("GOG skrypt: sciezki poza katalogiem gry i folderami uzytkownika odrzucone",
          "[fast][client][gog]") {
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"{app}/../x.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"C:/Windows/win.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"{commonappdata}/x.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"\\\\serwer\\udzial\\x.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"x.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"supportData","arguments":{"source":"{userdocs}/a","target":"{app}","type":"file"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"saveToFile","arguments":{"filename":"{userdocs}/a.txt","text":"x"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"{nieznany}/a.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(R"({"install":{"action":"supportData","arguments":{"target":"{app}/x","type":"file"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"{app}/CON.ini","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setIni","arguments":{"filename":"{app}/a.ini:ads","section":"s","keyName":"k","keyValue":"v"}}})"));
    CHECK(path_inside(R"(D:\Gry\Gra)", R"(d:\gry\gra\)"));
    CHECK_FALSE(plan_script("{zly json", folders(), "1").has_value());
    CHECK_FALSE(plan_script(std::string(kMaxScriptBytes + 1, ' '), folders(), "1").has_value());
    CHECK(plan_script(R"({"x":1})", folders(), "1").value().empty());
}

TEST_CASE("GOG skrypt: setRegistry - galezie, typy, klucze systemowe", "[fast][client][gog]") {
    const auto steps = plan(R"(
        {"install":{"action":"setRegistry","arguments":{"root":"HKEY_LOCAL_MACHINE","subkey":"Software/BioWare/Dragon Age","valueName":"Path","valueData":"{app}","valueType":"string"}}},
        {"install":{"action":"setRegistry","arguments":{"root":"HKEY_CURRENT_USER","subkey":"Software\\Playdead\\INSIDE","valueName":"v","valueData":"0x10","valueType":"dword"}}},
        {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"SOFTWARE\\WOW6432Node\\GOG.com\\Games\\{productID}","valueName":"x","valueData":"AQID","valueType":"binary"}}},
        {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Microsoft\\Windows\\CurrentVersion\\Run","valueName":"x","valueData":"evil.exe"}}},
        {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra","valueName":"u","valueData":"{uninstallexe}"}}},
        {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Classes\\exefile","valueName":"","valueData":"x"}}}
    )");
    REQUIRE(steps.size() == 6);
    CHECK(steps[0].reg == RegValue{RegHive::hklm, R"(Software\BioWare\Dragon Age)", "Path", RegType::sz,
                                   R"(D:\Gry\Gra)", false});
    CHECK(steps[1].reg ==
          RegValue{RegHive::hkcu, R"(Software\Playdead\INSIDE)", "v", RegType::dword, "16", false});
    CHECK(steps[2].reg == RegValue{RegHive::hklm, R"(Software\GOG.com\Games\1207658924)", "x",
                                   RegType::binary, "\x01\x02\x03", true});
    CHECK(steps[3].kind == ScriptStep::Kind::skipped);  // drzewo systemowe
    CHECK(steps[4].kind == ScriptStep::Kind::skipped);  // funkcja instalatora
    CHECK(steps[5].kind == ScriptStep::Kind::skipped);

    CHECK(rejected(
        R"({"install":{"action":"setRegistry","arguments":{"root":"HKEY_CLASSES_ROOT","subkey":"Software\\x","valueName":"a","valueData":"b"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"System\\CurrentControlSet","valueName":"a","valueData":"b"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\x","valueName":"a","valueData":"zz","valueType":"dword"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\x","valueName":"a","valueData":"b","valueType":"multistring"}}})"));
    CHECK(rejected(
        R"({"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\x","valueName":"a","valueData":"a\nb"}}})"));

    CHECK(allowed_subkey(R"(Software\GOG.com\Games\1)"));
    CHECK_FALSE(allowed_subkey(R"(Software\..\SYSTEM)"));
    CHECK_FALSE(allowed_subkey(R"(Software\Policies\x)"));
    CHECK_FALSE(allowed_subkey(R"(SOFTWARE\Khronos\Vulkan\ImplicitLayers)"));
    CHECK_FALSE(allowed_subkey(R"(Software\Wow6432Node\Microsoft)"));
    CHECK_FALSE(allowed_subkey(R"(Software\\x)"));
    CHECK_FALSE(allowed_subkey("Software"));
}

TEST_CASE("GOG skrypt: plik .reg - ucieczki, typy, widoki i usuwanie", "[fast][client][gog]") {
    const std::vector<RegValue> v = {
        {RegHive::hklm, R"(Software\GOG.com\Games\1)", "PATH", RegType::sz, R"(D:\Gry\"A")", false},
        {RegHive::hklm, R"(Software\GOG.com\Games\1)", "n", RegType::dword, "255", false},
        {RegHive::hklm, R"(Software\Gra)", "", RegType::expand_sz, "%X%", true},
        {RegHive::hklm, R"(Software\Gra)", "b", RegType::binary, std::string("\x00\xff", 2), true},
    };
    const std::string text = reg_file(v, false);
    CHECK(text.starts_with("Windows Registry Editor Version 5.00\r\n"));
    CHECK(text.find("[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1]\r\n\"PATH\"=\"D:"
                    "\\\\Gry\\\\\\\"A\\\"\"") != std::string::npos);
    CHECK(text.find("[HKEY_LOCAL_MACHINE\\SOFTWARE\\GOG.com\\Games\\1]") !=
          std::string::npos);  // widok natywny
    CHECK(text.find("\"n\"=dword:000000ff") != std::string::npos);
    CHECK(text.find("@=hex(2):25,00,58,00,25,00,00,00") != std::string::npos);
    CHECK(text.find("\"b\"=hex:00,ff") != std::string::npos);
    CHECK(text.find("[HKEY_LOCAL_MACHINE\\SOFTWARE\\Gra]") ==
          std::string::npos);  // wow64: tylko widok 32-bit
    CHECK(reg_file(v, true).find("\"PATH\"=-") != std::string::npos);
    const std::string dropped = reg_file(v, true,
                                         {{.hive = RegHive::hklm, .subkey = R"(Software\Gra)", .wow64 = true},
                                          {.hive = RegHive::hkcu, .subkey = R"(Software\Gra)"}});
    CHECK(
        dropped.ends_with("\r\n[-HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Gra]\r\n"
                          "\r\n[-HKEY_CURRENT_USER\\Software\\Gra]\r\n"));

    CHECK_FALSE(check_reg_value(
        {RegHive::hklm, R"(Software\x)", "a", RegType::sz, std::string(kMaxRegText + 1, 'x'), false}));
    CHECK_FALSE(check_reg_value({RegHive::hklm, R"(Software\x)", "a\x01", RegType::sz, "x", false}));
    CHECK_FALSE(check_reg_value({RegHive::hklm, R"(Software\Microsoft\x)", "a", RegType::sz, "x", false}));
}

TEST_CASE("GOG skrypt: wartosci instalatora GOG, jezyk i INI", "[fast][client][gog]") {
    GogInstallInfo info;
    info.product_id = "1207658924";
    info.title = "Gra";
    info.language = "pt-BR";
    info.app = R"(D:\Gry\Gra\)";
    info.exe = "bin/game.exe";
    info.arguments = "-x";
    info.install_date = "2026-12-12 12:00:00";
    const auto vals = gog_install_values(info);
    const auto get = [&](const std::string& n) {
        for (const auto& v : vals) {
            if (v.name == n) {
                return v.data;
            }
        }
        return std::string("?");
    };
    CHECK(get("PATH") == R"(D:\Gry\Gra)");
    CHECK(get("EXE") == R"(D:\Gry\Gra\bin\game.exe)");
    CHECK(get("EXEFILE") == "game.exe");
    CHECK(get("WORKINGDIR") == R"(D:\Gry\Gra\)");
    CHECK(get("LAUNCHCOMMAND") == R"(D:\Gry\Gra\bin\game.exe -x)");
    CHECK(get("LANGUAGE") == "brazilian");
    CHECK(get("SAVEGAMEFOLDER") == R"(D:\Gry\Gra\)");
    CHECK(gog_language_name("") == "english");
    CHECK(gog_language_name("pl-PL") == "polish");

    CHECK(ini_set("", "S", "k", "v") == "[S]\r\nk=v\r\n");
    CHECK(ini_set("[a]\nx=1\n\n[S]\nK = 0\n", "s", "k", "v") == "[a]\nx=1\n\n[S]\nk=v\n");
    CHECK(ini_set("[S]\r\nx=1\r\n\r\n[T]\r\n", "S", "k", "v") == "[S]\r\nx=1\r\nk=v\r\n\r\n[T]\r\n");
    CHECK(ini_set("x=1", "S", "k", "v") == "x=1\n\n[S]\nk=v\n");
}

TEST_CASE("GOG skrypt 5c-35: installSDB - plik .sdb z katalogu gry i GUID", "[fast][client][gog]") {
    const auto ok = plan(
        R"({"install":{"action":"installSDB","arguments":{"sdbFile":"{app}/goggame.sdb","GUID":"{{396435CD-b11c-428d-91d1-d62966feb7ba}"}}})");
    REQUIRE(ok.size() == 1);
    CHECK(ok[0].kind == ScriptStep::Kind::install_sdb);
    CHECK(ok[0].target == fs::path(R"(D:\Gry\Gra\goggame.sdb)"));
    CHECK(ok[0].value == "{396435cd-b11c-428d-91d1-d62966feb7ba}");
    for (
        const char* bad :
        {R"({"install":{"action":"installSDB","arguments":{"sdbFile":"{userdocs}/x.sdb","GUID":"{396435cd-b11c-428d-91d1-d62966feb7ba}"}}})",
         R"({"install":{"action":"installSDB","arguments":{"sdbFile":"{app}/x.exe","GUID":"{396435cd-b11c-428d-91d1-d62966feb7ba}"}}})",
         R"({"install":{"action":"installSDB","arguments":{"sdbFile":"{app}/x.sdb","GUID":"396435cd"}}})"}) {
        const auto st = plan(bad);
        REQUIRE(st.size() == 1);
        CHECK(st[0].kind == ScriptStep::Kind::skipped);
    }
    CHECK(sdb_guid("396435CD-B11C-428D-91D1-D62966FEB7BA") == "{396435cd-b11c-428d-91d1-d62966feb7ba}");
    CHECK_FALSE(sdb_guid("{396435cd-b11c-428d-91d1-d62966feb7bz}").has_value());
}

TEST_CASE("GOG flagi zgodnosci 5c-35: Layers w HKCU i HKLM, bez RUNASADMIN i nieznanych",
          "[fast][client][gog]") {
    const fs::path app = R"(D:\Gry\Gra)";
    const auto st = compat_layer_steps(
        R"({"playTasks":[
          {"type":"FileTask","path":"prophecy.exe","compatibilityFlags":"WIN98 HIGHDPIAWARE RUNASADMIN"},
          {"type":"FileTask","path":"bin\\tool.exe","compatibilityFlags":"16BitColor zly&flag"},
          {"type":"FileTask","path":"..\\poza.exe","compatibilityFlags":"WIN98"},
          {"type":"FileTask","path":"manual.pdf","compatibilityFlags":"WIN98"},
          {"type":"URLTask","link":"x","compatibilityFlags":"WIN98"},
          {"type":"FileTask","path":"bez.exe"}]})",
        app);
    std::vector<std::string> regs;
    std::size_t skipped = 0;
    for (const auto& s : st) {
        if (s.kind == ScriptStep::Kind::skipped) {
            ++skipped;
            continue;
        }
        REQUIRE(s.kind == ScriptStep::Kind::registry);
        CHECK(check_reg_value(s.reg));
        CHECK_FALSE(s.reg.wow64);
        regs.push_back((s.reg.hive == RegHive::hklm ? "hklm " : "hkcu ") + s.reg.name + "=" + s.reg.data);
    }
    CHECK(regs == std::vector<std::string>{R"(hkcu D:\Gry\Gra\prophecy.exe=WIN98 HIGHDPIAWARE)",
                                           R"(hklm D:\Gry\Gra\prophecy.exe=WIN98 HIGHDPIAWARE)",
                                           R"(hkcu D:\Gry\Gra\bin\tool.exe=16BITCOLOR)",
                                           R"(hklm D:\Gry\Gra\bin\tool.exe=16BITCOLOR)"});
    CHECK(skipped == 4);  // RUNASADMIN, nieznana flaga, plik poza grą, .pdf
    CHECK(compat_layer_steps("nie json", app).empty());

    RegValue v;
    v.hive = RegHive::hklm;
    v.subkey = std::string(kLayersKey);
    v.name = R"(D:\Gry\Gra\prophecy.exe)";
    v.data = "WIN98 HIGHDPIAWARE";
    CHECK(check_layer_value(v));
    for (const char* bad : {"RUNASADMIN", "WIN98  HIGHDPIAWARE", "WIN98 ", "win98", "", "WIN98\r\nX"}) {
        v.data = bad;
        CHECK_FALSE(check_layer_value(v));
    }
    v.data = "WIN98";
    v.name = "prophecy.exe";
    CHECK_FALSE(check_layer_value(v));
    v.name = R"(D:\Gry\Gra\prophecy.bat)";
    CHECK_FALSE(check_layer_value(v));
    v.name = R"(D:\Gry\Gra\prophecy.exe)";
    v.subkey = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    CHECK_FALSE(check_reg_value(v));
}
