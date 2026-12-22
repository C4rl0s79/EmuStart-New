// Akcja `Execute` (5c-35): parser `.cmd` (port EmustartNXT `gogexec.py`), sprawdzanie kroków administratora,
// polecenie sesji podniesienia.
#include "es/cli/app/gog_elevated.hpp"
#include "es/cli/app/gog_exec.hpp"
#include "es/cli/app/gog_script.hpp"
#include "es/cli/infra/process.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <random>

using namespace es::cli::app;
namespace fs = std::filesystem;

namespace {

const fs::path kDir = R"(D:\Gry\Gra)";

struct Tmp {
    fs::path root = fs::temp_directory_path() / ("es-exec-test-" + std::to_string(std::random_device{}()));
    Tmp() {
        fs::remove_all(root);
        fs::create_directories(root / "bin");
        for (const char* f : {"goggame-1.info", "bin/run.exe", "bin/clean.bat", "filter.ax", "old.sdb"}) {
            std::ofstream(root / f) << "x";
        }
    }
    ~Tmp() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    Tmp(const Tmp&) = delete;
    Tmp& operator=(const Tmp&) = delete;
    Tmp(Tmp&&) = delete;
    Tmp& operator=(Tmp&&) = delete;
};

}  // namespace

TEST_CASE("GOG Execute: skrypty .cmd z biblioteki jako wlasne kroki", "[fast][client][gog]") {
    // add_reg.cmd (FreeSpace 2): zmienne, podciąg, /reg:32, typy.
    const auto reg = parse_cmd(
        "@echo off\r\nSET locpath=%~dp0\r\nSET locpath=%locpath:~0,-1%\r\n\r\n"
        "SET regpath=\"HKEY_LOCAL_MACHINE\\SOFTWARE\\Volition\\Freespace2\"\r\n"
        "::echo %locpath%\r\n"
        "REG ADD %regpath% /v \"EregCount\" /t REG_DWORD /d 3 /f /reg:32\r\n"
        "REG ADD %regpath% /v \"Path\" /t REG_SZ /d \"%locpath%\" /f /reg:32\r\n"
        "REG ADD HKCU\\Software\\Gra /v Bin /t REG_BINARY /d 00ff /f\r\nexit\r\n",
        kDir);
    REQUIRE(reg.has_value());
    REQUIRE(reg->size() == 3);
    CHECK(reg->at(0).reg->hive == RegHive::hklm);
    CHECK(reg->at(0).reg->subkey == "SOFTWARE\\Volition\\Freespace2");
    CHECK(reg->at(0).reg->wow64);
    CHECK(reg->at(0).reg->type == RegType::dword);
    CHECK(reg->at(0).reg->data == "3");
    CHECK(reg->at(1).reg->data == R"(D:\Gry\Gra)");
    CHECK(reg->at(2).reg->hive == RegHive::hkcu);
    CHECK(reg->at(2).reg->data == std::string("\0\xff", 2));

    // 5c-35e: linia pusta dopiero po rozwinięciu zmiennej jest pomijana (wcześniej front() pustego wektora).
    const auto blank = parse_cmd("set X=\r\n%X%\r\n  %X%  \r\nregsvr32 /s a.ax\r\n", kDir);
    REQUIRE(blank.has_value());
    CHECK(blank->size() == 1);
    // 5c-35e: wykładniczy wzrost zmiennej i ogromny podciąg bez przepełnienia.
    std::string grow = "set a=xxxxxxxxxxxxxxxx\r\n";
    for (int k = 0; k < 16; ++k) {
        grow += "set a=%a%%a%%a%%a%\r\n";
    }
    CHECK_FALSE(parse_cmd(grow, kDir).has_value());
    const auto sub =
        parse_cmd("set a=abc\r\nREG ADD HKCU\\Software\\Gra /v x /d %a:~1,2147483647% /f\r\n", kDir);
    REQUIRE(sub.has_value());
    CHECK(sub->at(0).reg->data == "bc");

    // firewall.cmd, ac3.cmd, removesdb.cmd, directplay.cmd.
    const auto fw = parse_cmd(
        "netsh advfirewall firewall add rule name=\"DOOM 3\" dir=in action=allow "
        "program=\"%~dp0Doom3.exe\" enable=yes\r\n",
        kDir);
    REQUIRE(fw.has_value());
    REQUIRE(fw->size() == 1);
    CHECK(fw->at(0).op->kind == AdminOp::Kind::firewall_add);
    CHECK(fw->at(0).op->name == "DOOM 3");
    CHECK(fw->at(0).op->file == fs::path(R"(D:\Gry\Gra\Doom3.exe)"));
    const auto ac3 = parse_cmd(
        "@ECHO OFF\r\n:: WC4 only\r\nSET locpath=%~dp0\r\nregsvr32 /s \"%locpath%ac3filter.ax\"\r\n", kDir);
    REQUIRE(ac3.has_value());
    CHECK(ac3->at(0).op->kind == AdminOp::Kind::regsvr);
    CHECK(ac3->at(0).op->file == fs::path(R"(D:\Gry\Gra\ac3filter.ax)"));
    const auto sdb = parse_cmd("sdbinst -q -u \"%~dp0goggame.sdb\"\r\n", kDir);
    REQUIRE(sdb.has_value());
    CHECK(sdb->at(0).op->kind == AdminOp::Kind::sdb_remove_file);
    const auto dp = parse_cmd(
        "IF %X% == 32 (\r\n %SYSTEMROOT%\\system32\\DISM.EXE /Online /enable-feature "
        "/FeatureName:\"DirectPlay\" /all /NoRestart\r\n) ELSE (\r\n)\r\n",
        kDir);
    REQUIRE(dp.has_value());
    CHECK(dp->at(0).op->kind == AdminOp::Kind::feature);

    // Inne polecenia: skrypt uruchamiany bez zmian.
    CHECK_FALSE(parse_cmd("del *.txt\r\n", kDir).has_value());
    CHECK_FALSE(parse_cmd("REG ADD HKCR\\x /v a /d b /f\r\n", kDir).has_value());
    CHECK_FALSE(
        parse_cmd("REG ADD HKLM\\Software\\x /v a /t REG_DWORD /d %NIEZNANA% /f\r\n", kDir).has_value());
    CHECK_FALSE(parse_cmd("regsvr32 /u /s a.ax\r\n", kDir).has_value());
}

TEST_CASE("GOG Execute: kroki administratora tylko z katalogu gry, polecenie sesji sprawdzone",
          "[fast][client][gog]") {
    Tmp t;
    AdminOp exec{
        .kind = AdminOp::Kind::exec, .file = t.root / "bin" / "run.exe", .args = "/Q:A", .root = t.root};
    CHECK(check_admin_op(exec).empty());
    CHECK(admin_op_from(admin_op_json(exec)) == exec);
    AdminOp bad = exec;
    bad.file = fs::temp_directory_path() / "poza.exe";
    std::ofstream(bad.file) << "x";
    CHECK_FALSE(check_admin_op(bad).empty());
    fs::remove(bad.file);
    bad = exec;
    bad.root = t.root / "bin";  // bez goggame-*.info
    CHECK_FALSE(check_admin_op(bad).empty());
    bad = exec;
    bad.file = t.root / "bin" / "clean.bat";
    bad.args = "%PATH%";
    CHECK_FALSE(check_admin_op(bad).empty());
    bad.args = "& del *";  // 5c-35e: `&` w cudzysłowie, cmd.exe czyta dosłownie
    CHECK(check_admin_op(bad).empty());
    bad.args = "";
    CHECK(check_admin_op(bad).empty());
    CHECK(es::cli::infra::script_args({LR"(C:\Gry\a b\run.bat)", L"-x", L"x&y", L""}) ==
          std::wstring(LR"(/d /v:off /s /c ""C:\Gry\a b\run.bat" -x "x&y" """)"));
    CHECK_FALSE(es::cli::infra::script_args({LR"(C:\100%Gra%\run.bat)"}).has_value());

    // 5c-35e: cofanie regsvr32 tylko dla pliku gry; zapora po nazwie i programie.
    CHECK_FALSE(
        undo_of({.kind = AdminOp::Kind::regsvr, .file = R"(C:\Windows\System32\quartz.dll)", .root = t.root})
            .has_value());
    CHECK(undo_of({.kind = AdminOp::Kind::regsvr, .file = t.root / "filter.ax", .root = t.root})->kind ==
          AdminOp::Kind::unregsvr);
    const auto fw =
        undo_of({.kind = AdminOp::Kind::firewall_add, .name = "Gra", .file = exec.file, .root = t.root});
    CHECK(fw->file == exec.file);
    CHECK(check_admin_op(*fw).empty());
    CHECK_FALSE(check_admin_op({.kind = AdminOp::Kind::firewall_remove, .name = "Gra"}).empty());

    CHECK(check_admin_op({.kind = AdminOp::Kind::regsvr, .file = t.root / "filter.ax", .root = t.root})
              .empty());
    // 5c-35e: plik spoza katalogu gry (systemowa DLL, UNC) nie dostaje praw administratora, jak NXT
    // `_check_op`.
    CHECK_FALSE(
        check_admin_op(
            {.kind = AdminOp::Kind::regsvr, .file = R"(C:\Windows\System32\quartz.dll)", .root = t.root})
            .empty());
    CHECK_FALSE(check_admin_op({.kind = AdminOp::Kind::regsvr, .file = t.root / "filter.ax"}).empty());
    CHECK_FALSE(check_admin_op(
                    {.kind = AdminOp::Kind::firewall_add, .name = "Gra\\", .file = exec.file, .root = t.root})
                    .empty());  // `\` przed cudzysłowem netsh
    AdminOp cwd_out = exec;
    cwd_out.cwd = fs::temp_directory_path();
    CHECK_FALSE(check_admin_op(cwd_out).empty());
    cwd_out.cwd = t.root / "bin";
    CHECK(check_admin_op(cwd_out).empty());
    CHECK_FALSE(es::cli::infra::script_args({L"run.bat", std::wstring(L"a\0b", 3)}).has_value());
    CHECK_FALSE(check_admin_op({.kind = AdminOp::Kind::regsvr, .file = t.root / "bin" / "run.exe"}).empty());
    CHECK_FALSE(check_admin_op({.kind = AdminOp::Kind::feature, .name = "TelnetClient"}).empty());
    CHECK_FALSE(check_admin_op({.kind = AdminOp::Kind::firewall_remove, .name = "x\" & calc"}).empty());
    CHECK(check_admin_op({.kind = AdminOp::Kind::sdb_remove_file, .file = t.root / "old.sdb", .root = t.root})
              .empty());
    CHECK(undo_of({.kind = AdminOp::Kind::firewall_add, .name = "Gra"})->kind ==
          AdminOp::Kind::firewall_remove);
    CHECK_FALSE(undo_of({.kind = AdminOp::Kind::feature, .name = "DirectPlay"}).has_value());
    CHECK(admin_exit_ok({.kind = AdminOp::Kind::feature}, 3010));
    CHECK_FALSE(admin_exit_ok({.kind = AdminOp::Kind::regsvr}, 3));

    // es-elevate: krok spoza katalogu gry odrzucony, poprawny wykonany.
    std::vector<AdminOp> ran;
    ElevatedHandlers h;
    h.admin = [&](const AdminOp& op) {
        ran.push_back(op);
        return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
    };
    CHECK(decode_reg_reply(handle_elevated_request(encode_admin_request(exec), h)).has_value());
    AdminOp outside = exec;
    outside.file = R"(C:\Windows\System32\cmd.exe)";
    CHECK_FALSE(decode_reg_reply(handle_elevated_request(encode_admin_request(outside), h)).has_value());
    CHECK_FALSE(decode_reg_reply(handle_elevated_request(R"({"op":"admin","step":"{}"})", h)).has_value());
    REQUIRE(ran.size() == 1);
    CHECK(ran[0].admin);

    // Polecenie wykonania: programy systemowe z pełnej ścieżki, skrypt przez cmd.exe (infra::script_args).
    std::vector<std::wstring> cmds;
    const RunIn spy = [&](const fs::path& exe, const std::wstring& args, const fs::path&) {
        cmds.push_back(exe.filename().wstring() + L" " + args);
        return ElevatedRun{true, 0, 0};
    };
    REQUIRE(run_admin_op({.kind = AdminOp::Kind::regsvr, .file = t.root / "filter.ax", .root = t.root}, spy)
                .has_value());
    bad.file = t.root / "bin" / "clean.bat";
    REQUIRE(run_admin_op(bad, spy).has_value());
    CHECK_FALSE(run_admin_op(outside, spy).has_value());
    REQUIRE(cmds.size() == 2);
    CHECK(cmds[0].starts_with(L"regsvr32.exe /s \""));
    CHECK(cmds[1].starts_with(L"cmd.exe /d /v:off /s /c \"\""));  // 5c-35e: jak start gry
}

TEST_CASE(
    "GOG skrypt: Execute - gameux pominiety, galaxy bez uruchamiania, attrib +r, program z katalogu gry",
    "[fast][client][gog]") {
    ScriptFolders f;
    f.app = kDir;
    const auto plan = [&](const std::string& a) {
        auto r =
            plan_script(R"({"actions":[{"install":{"action":"Execute","arguments":)" + a + "}}]}", f, "1");
        REQUIRE(r.has_value());
        REQUIRE(r->size() == 1);
        return r->front();
    };
    CHECK(plan(R"({"executable":"{app}/gameux.cmd","runAsAdmin":true})").kind == ScriptStep::Kind::skipped);
    CHECK(plan(R"({"executable":"{app}/galaxy_gra_1.exe","runAsAdmin":true})").kind ==
          ScriptStep::Kind::galaxy);
    CHECK(plan(R"({"executable":"{sys}/cmd.exe","runAsAdmin":true})").kind == ScriptStep::Kind::skipped);
    CHECK(plan(R"({"executable":"{app}/../zly.exe"})").kind == ScriptStep::Kind::skipped);
    CHECK(plan(R"({"executable":"{supportDir}/add/x.msi","runAsAdmin":true})").kind ==
          ScriptStep::Kind::skipped);
    const auto at =
        plan(R"({"argument":"+r fsgame.ltx","executable":"{sys}/attrib.exe","workingDir":"{app}"})");
    CHECK(at.kind == ScriptStep::Kind::read_only);
    CHECK(at.target == fs::path(R"(D:\Gry\Gra\fsgame.ltx)"));
    const auto ex = plan(R"({"executable":"removesdb.cmd","runAsAdmin":true})");
    CHECK(ex.kind == ScriptStep::Kind::execute);
    CHECK(ex.admin);
    CHECK(ex.target == fs::path(R"(D:\Gry\Gra\removesdb.cmd)"));
    const auto cl = plan(R"({"executable":"clean.bat","runAsAdmin":false})");
    CHECK(cl.kind == ScriptStep::Kind::execute);
    CHECK_FALSE(cl.admin);
}
