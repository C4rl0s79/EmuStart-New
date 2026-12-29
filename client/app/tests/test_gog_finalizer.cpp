// GogFinalizer na prawdziwych plikach w katalogu tymczasowym, z atrapą rejestru i atrapą okna UAC.
#include "gog_fakes.hpp"
#include "server_fixture.hpp"

#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <algorithm>
#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es::cli::app;
using es_cli_test::Dir;
namespace fs = std::filesystem;

namespace {

using es_cli_test::FakeRegistry;

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void spit(const fs::path& p, std::string_view s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

// Jak `reg.exe import`: tylko odczyt, współdzielenie tylko odczytu — nie otworzy pliku, do którego ktoś ma
// zapis.
std::string read_like_reg_exe(const std::wstring& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::string out(1U << 20U, '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr);
    CloseHandle(h);
    out.resize(ok != 0 ? got : 0);
    return out;
}

// UTF-16LE z BOM → ASCII (pliki .reg w testach są w ASCII).
std::string ascii(const std::string& utf16) {
    std::string out;
    for (std::size_t i = 2; i + 1 < utf16.size(); i += 2) {
        out += utf16[i];
    }
    return out;
}

struct Env {
    Dir dir;
    infra::ClientRoot root = infra::ClientRoot::open(dir.path / "klient").value();
    bool made = std::filesystem::create_directories(root.data());  // open_client_db nie tworzy katalogu
    es::db::Database db = infra::open_client_db(dir.path / "klient" / "data" / "client.sqlite").value();
    FakeRegistry reg;
    bool allow_uac = true;
    std::uint32_t uac_error = kUacCancelled;  // gdy !allow_uac: odmowa albo błąd uruchomienia
    std::vector<std::string> imports;         // treść plików .reg przekazanych do „reg.exe”
    fs::path app = dir.path / "klient" / "games" / "Gra";
    ScriptFolders user;
    GogFinalizer fin;

    Env()
        : fin(
              db, root, reg,
              [this](const fs::path& exe, const std::wstring& args) -> ElevatedRun {
                  CHECK(exe.filename() == "reg.exe");
                  const std::wstring file = args.substr(8, args.size() - 9);  // import "<plik>"
                  if (!allow_uac) {
                      return {false, 0, uac_error};
                  }
                  imports.push_back(ascii(read_like_reg_exe(file)));
                  return {true, imports.back().empty() ? 1U : 0U};
              },
              [this](const fs::path&) { return user; }) {
        user.documents = dir.path / "Dokumenty";
        user.app_data = dir.path / "AppData";
        user.local_app_data = dir.path / "Local";
        user.saved_games = dir.path / "Zapisy";
        fs::create_directories(app);
        fs::create_directories(user.documents);
    }

    [[nodiscard]] GogInstallInfo info() const {
        GogInstallInfo i;
        i.product_id = "1001";
        i.title = "Gra";
        i.app = app;
        i.exe = "game.exe";
        i.install_date = "2026-12-12 12:00:00";
        return i;
    }
};

constexpr std::string_view kScript = R"({"actions":[
  {"install":{"action":"supportData","arguments":{"source":"{supportDir}/app/dosbox.conf","target":"{app}","type":"file"}}},
  {"install":{"action":"supportData","arguments":{"source":"{app}/cfg","target":"{userdocs}/Gra","type":"folder"}}},
  {"install":{"action":"supportData","arguments":{"target":"{app}/cloud_saves","type":"folder"}}},
  {"install":{"action":"setIni","arguments":{"filename":"{userdocs}/Gra/gra.ini","section":"Path","keyName":"Dir","keyValue":"{app}"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Wydawca\\Gra","valueName":"Path","valueData":"{app}"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Path","valueData":"{app}"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\GOG.com\\Games\\1001","valueName":"EXE","valueData":"wlasny.exe"}}},
  {"install":{"action":"Execute","arguments":{"executable":"{app}/setup.exe"}}}
]})";

}  // namespace

TEST_CASE("GogFinalizer: kroki skryptu, HKCU, HKLM jednym UAC i cofniecie", "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script", kScript);
    spit(e.app / "__support" / "app" / "dosbox.conf", "[dosbox]");
    spit(e.app / "cfg" / "a.cfg", "a");
    spit(e.user.documents / "Gra" / "a.cfg", "zmieniony przez gracza");  // istniał: nie jest „utworzony”
    e.reg.values["hkcu|Software\\Wydawca\\Gra|Path"] = {
        RegHive::hkcu, R"(Software\Wydawca\Gra)", "Path", RegType::sz, "stara", false};

    CHECK_FALSE(e.fin.state("gog:1001").value().has_value());
    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE(r.has_value());
    CHECK_FALSE(r->hklm_pending);
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(false));
    CHECK(slurp(e.app / "dosbox.conf") == "[dosbox]");
    CHECK(slurp(e.user.documents / "Gra" / "a.cfg") == "a");
    CHECK(fs::is_directory(e.app / "cloud_saves"));
    CHECK(slurp(e.user.documents / "Gra" / "gra.ini").find("Dir=" + e.app.string()) != std::string::npos);
    CHECK(e.reg.values.at("hkcu|Software\\Wydawca\\Gra|Path").data == e.app.string());
    REQUIRE(e.imports.size() == 1);  // jedno UAC na grę
    const std::string& reg = e.imports.front();
    CHECK(reg.find("[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Wydawca\\Gra]") != std::string::npos);
    CHECK(reg.find("\"EXE\"=\"wlasny.exe\"") != std::string::npos);  // wartość skryptu wygrywa z instalatorem
    CHECK(reg.find("\"GAMENAME\"=\"Gra\"") != std::string::npos);
    CHECK(reg.find("setup.exe") == std::string::npos);
    CHECK(fs::is_empty(e.root.data() / "tmp"));  // plik .reg usunięty po imporcie
    CHECK(fs::exists(e.root.data() / "logs" / "finalize-gog-1001.log"));

    // Ponowna finalizacja zakończonej gry nic nie robi.
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    CHECK(e.imports.size() == 1);

    REQUIRE(e.fin.add_requires("gog:1001", {"gogr:MSVC2017"}).has_value());
    const auto deps = e.fin.undo("gog:1001", e.app);
    REQUIRE(deps.has_value());
    CHECK(*deps == std::vector<std::string>{"gogr:MSVC2017"});
    CHECK_FALSE(fs::exists(e.app / "dosbox.conf"));
    CHECK_FALSE(fs::exists(e.app / "cloud_saves"));
    CHECK_FALSE(fs::exists(e.user.documents / "Gra" / "gra.ini"));
    CHECK(fs::exists(e.user.documents / "Gra" / "a.cfg"));                       // plik gracza zostaje
    CHECK(e.reg.values.at("hkcu|Software\\Wydawca\\Gra|Path").data == "stara");  // poprzednia wartość wraca
    REQUIRE(e.imports.size() == 2);
    CHECK(e.imports.back().find("\"Path\"=-") != std::string::npos);
    CHECK(e.fin.users_of("gogr:MSVC2017", "inna").value() == 1);  // wiersz zależności do `forget`
    REQUIRE(e.fin.forget("gog:1001").has_value());
    CHECK(e.fin.users_of("gogr:MSVC2017", "inna").value() == 0);
}

TEST_CASE("GogFinalizer: odmowa UAC zostawia krok HKLM do ponowienia", "[fast][client][gog]") {
    Env e;
    e.allow_uac = false;
    const auto r = e.fin.finalize("gog:1001", e.info());  // bez skryptu: tylko wartości instalatora GOG
    REQUIRE(r.has_value());
    CHECK(r->hklm_pending);
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(true));
    e.allow_uac = true;
    const auto again = e.fin.finalize("gog:1001", e.info());
    REQUIRE(again.has_value());
    CHECK_FALSE(again->hklm_pending);
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(false));
    CHECK(e.imports.size() == 1);  // odmowa: reg.exe nie startuje
}

TEST_CASE("GogFinalizer: blad uruchomienia reg.exe to blad, nie odmowa UAC", "[fast][client][gog]") {
    Env e;
    e.allow_uac = false;
    e.uac_error = 1;  // ERROR_INVALID_FUNCTION (np. ramdysk)
    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().message.find("nie uruchomił reg.exe") != std::string::npos);
}

TEST_CASE("GogFinalizer: przerwana finalizacja cofnieta przed ponowieniem, zly skrypt to blad",
          "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script",
         R"({"actions":[{"install":{"action":"saveToFile","arguments":{"filename":"{app}/a.txt","text":"x"}}},
                        {"install":{"action":"supportData","arguments":{"source":"{app}/brak.dat","target":"{app}/x","type":"file"}}}]})");
    CHECK_FALSE(e.fin.finalize("gog:1001", e.info()).has_value());  // brak źródła
    CHECK(slurp(e.root.data() / "logs" / "finalize-gog-1001.log").find("błąd: supportData: brak źródła") !=
          std::string::npos);  // dziennik także przy błędzie
    CHECK(fs::exists(e.app / "a.txt"));
    CHECK_FALSE(e.fin.state("gog:1001").value().has_value());
    spit(
        e.app / "goggame-1001.script",
        R"({"actions":[{"install":{"action":"setIni","arguments":{"filename":"{app}/b.ini","section":"s","keyName":"k","keyValue":"v"}}}]})");
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    CHECK_FALSE(fs::exists(e.app / "a.txt"));  // krok przerwanej finalizacji cofnięty
    CHECK(fs::exists(e.app / "b.ini"));

    spit(
        e.app / "goggame-1001.script",
        R"({"actions":[{"install":{"action":"setIni","arguments":{"filename":"C:/Windows/win.ini","section":"s","keyName":"k","keyValue":"v"}}}]})");
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK_FALSE(e.fin.finalize("gog:1001", e.info()).has_value());
}

TEST_CASE("GogFinalizer: odinstalowanie kasuje tylko klucze utworzone przez instalacje",
          "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script", R"({"actions":[
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Nowy\\Gra","valueName":"A","valueData":"1"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Nowy\\Gra","valueName":"B","valueData":"2"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Stary","valueName":"C","valueData":"3"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca","valueName":"Path","valueData":"{app}"}}}
]})");
    e.reg.values["hkcu|Software\\Stary|Inna"] = {RegHive::hkcu, R"(Software\Stary)", "Inna", RegType::sz, "x",
                                                 false};
    e.reg.values["hklm|Software\\Wydawca|Inna"] = {
        RegHive::hklm, R"(Software\Wydawca)", "Inna", RegType::sz, "x", false};
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    REQUIRE(e.imports.size() == 1);
    CHECK(e.imports.front().find("[-") == std::string::npos);  // instalacja niczego nie kasuje

    e.reg.values["hkcu|Software\\Nowy\\Gra|Zapis"] = {RegHive::hkcu, R"(Software\Nowy\Gra)", "Zapis",
                                                      RegType::sz,   "gra zapisała później", false};
    struct RegCall {
        std::vector<RegValue> values;
        bool remove = false;
        std::vector<RegValue> drop_keys;
    };
    std::vector<RegCall> calls;
    e.fin.set_reg_importer([&](const std::vector<RegValue>& values, bool remove,
                               const std::vector<RegValue>& drop_keys) -> ClientResult<ElevatedRun> {
        calls.push_back({values, remove, drop_keys});
        return ElevatedRun{true, 0, 0};
    });
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(e.reg.removed_keys ==
          std::vector<std::string>{"Software\\Nowy\\Gra"});  // raz, nie przy każdej wartości
    CHECK_FALSE(e.reg.values.contains("hkcu|Software\\Nowy\\Gra|Zapis"));
    CHECK(e.reg.values.contains("hkcu|Software\\Stary|Inna"));  // klucz sprzed instalacji zostaje
    CHECK_FALSE(e.reg.values.contains("hkcu|Software\\Stary|C"));
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].remove);
    const auto has_drop = [&](std::string_view sub, bool wow64) {
        return std::ranges::any_of(calls[0].drop_keys,
                                   [&](const RegValue& k) { return k.subkey == sub && k.wow64 == wow64; });
    };
    CHECK(has_drop(R"(Software\GOG.com\Games\1001)", true));
    CHECK(has_drop(R"(Software\GOG.com\Games\1001)", false));  // widok natywny
    CHECK_FALSE(has_drop(R"(Software\Wydawca)", true));        // istniał przed instalacją
    CHECK_FALSE(has_drop(R"(Software\Wydawca)", false));
    CHECK(std::ranges::any_of(calls[0].values, [](const RegValue& v) { return v.name == "Path"; }));
}

TEST_CASE("GogFinalizer: cofniecie HKLM przywraca poprzednie wartosci zamiast je usuwac",
          "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script", R"({"actions":[
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Path","valueData":"{app}"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Nowa","valueData":"1"}}}
]})");
    e.reg.values["hklm|Software\\Wydawca\\Gra|Path"] = {
        RegHive::hklm, R"(Software\Wydawca\Gra)", "Path", RegType::sz, "stara", false};
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    REQUIRE(e.imports.size() == 1);

    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    REQUIRE(e.imports.size() == 3);  // 0: zapis, 1: usunięcie nowych, 2: przywrócenie poprzednich
    const std::string& removed = e.imports[1];
    const std::string& restored = e.imports[2];
    CHECK(removed.find("\"Nowa\"=-") != std::string::npos);
    CHECK(removed.find("\"Path\"=-") == std::string::npos);
    CHECK(removed.find("[-") == std::string::npos);
    CHECK(restored.find("\"Path\"=\"stara\"") != std::string::npos);
}

TEST_CASE("GogFinalizer: redist raz na komputer, odmowa UAC do ponowienia, nieznany pominiety",
          "[fast][client][gog]") {
    Env e;
    const fs::path dir = e.dir.path / "klient" / "redist" / "MSVC2017";
    spit(dir / "__redist" / "MSVC2017" / "vcredist_x86.exe", "MZ");
    std::vector<std::wstring> runs;
    RedistOutcome::Kind next = RedistOutcome::Kind::declined;
    e.fin.set_redist_runner([&](const fs::path& exe, const std::wstring& args, std::string_view id) {
        CHECK(exe.filename() == "vcredist_x86.exe");
        CHECK(id == "MSVC2017");
        runs.push_back(args);
        return RedistOutcome{next, next == RedistOutcome::Kind::done ? 3010U : 0U,
                             "podpis: Microsoft Corporation"};
    });

    auto r = e.fin.run_redist("gogr:MSVC2017", dir);
    REQUIRE(r.has_value());
    CHECK(r->pending);  // odmowa w oknie UAC
    next = RedistOutcome::Kind::done;
    r = e.fin.run_redist("gogr:MSVC2017", dir);
    REQUIRE(r.has_value());
    CHECK_FALSE(r->pending);
    CHECK(runs == std::vector<std::wstring>{L"/install /quiet /norestart", L"/install /quiet /norestart"});
    REQUIRE(e.fin.run_redist("gogr:MSVC2017", dir).has_value());
    CHECK(runs.size() == 2);  // już zainstalowany: bez kolejnego UAC
    CHECK(r->failure.empty());
    CHECK(slurp(e.root.data() / "logs" / "finalize-gogr-MSVC2017.log").find("kod 3010") != std::string::npos);

    // Nieznany redist i odrzucony podpis: gra instaluje się dalej, wpis w dzienniku, bez uruchamiania.
    const fs::path isi = e.dir.path / "klient" / "redist" / "ISI";
    spit(isi / "scriptinterpreter.exe", "MZ");
    r = e.fin.run_redist("gogr:ISI", isi);
    REQUIRE(r.has_value());
    CHECK(r->log.front().find("nieznany redist") != std::string::npos);
    CHECK(e.db.query_text("SELECT state FROM finalize_steps WHERE package_id = 'gogr:ISI'").value() ==
          std::optional<std::string>("rejected"));  // 8-118: gra nie zostaje przez to niedokończona
    const fs::path dx = e.dir.path / "klient" / "redist" / "DirectX";
    spit(dx / "dxsetup.exe", "MZ");
    next = RedistOutcome::Kind::rejected;
    e.fin.set_redist_runner([&](const fs::path&, const std::wstring&, std::string_view) {
        return RedistOutcome{next, 0, "podpis: brak lub nieważny"};
    });
    r = e.fin.run_redist("gogr:DirectX", dx);
    REQUIRE(r.has_value());
    CHECK_FALSE(r->pending);
    CHECK(r->log.front().find("spoza allowlisty") != std::string::npos);
    CHECK(runs.size() == 2);
}

TEST_CASE("GogFinalizer 5c-23: HKLM przez sesje podniesienia bez wlasnego okna UAC, bez sesji jak dawniej",
          "[fast][client][gog]") {
    Env e;
    std::vector<std::vector<RegValue>> sent;
    bool session = true;
    e.fin.set_reg_importer([&](const std::vector<RegValue>& values, bool,
                               const std::vector<RegValue>&) -> std::optional<ClientResult<ElevatedRun>> {
        if (!session) {
            return std::nullopt;
        }
        sent.push_back(values);
        return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
    });
    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE(r.has_value());
    CHECK_FALSE(r->hklm_pending);
    REQUIRE(sent.size() == 1);
    CHECK(std::ranges::all_of(sent[0], [](const RegValue& v) { return v.hive == RegHive::hklm; }));
    CHECK(e.imports.empty());  // reg.exe z UAC klienta nie startuje

    // Odmowa w oknie UAC sesji: jak odrzucone okno — krok czeka na ponowienie.
    Env d;
    d.fin.set_reg_importer([](const std::vector<RegValue>&, bool,
                              const std::vector<RegValue>&) -> std::optional<ClientResult<ElevatedRun>> {
        return ClientResult<ElevatedRun>(ElevatedRun{});
    });
    const auto declined = d.fin.finalize("gog:1001", d.info());
    REQUIRE(declined.has_value());
    CHECK(declined->hklm_pending);

    // Bez sesji (np. odinstalowanie): własne okno UAC jak dawniej.
    session = false;
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(e.imports.size() == 1);
}

TEST_CASE("GogFinalizer 5c-35: baza zgodnosci po HKLM w sesji, odmowa do ponowienia, cofniecie po GUID",
          "[fast][client][gog]") {
    Env e;
    spit(
        e.app / "goggame-1001.script",
        R"({"actions":[{"install":{"action":"installSDB","arguments":{"sdbFile":"{app}/goggame.sdb","GUID":"{396435cd-b11c-428d-91d1-d62966feb7ba}"}}}]})");
    spit(e.app / "goggame.sdb", "sdb");
    std::vector<std::string> calls;
    bool allow = false;
    e.fin.set_reg_importer([&](const std::vector<RegValue>&, bool,
                               const std::vector<RegValue>&) -> std::optional<ClientResult<ElevatedRun>> {
        calls.emplace_back("reg");
        return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
    });
    e.fin.set_sdb_runner([&](const fs::path& file, const std::string& guid,
                             bool remove) -> std::optional<ClientResult<ElevatedRun>> {
        calls.push_back((remove ? "sdb-u " : "sdb ") + file.filename().string() + " " + guid);
        return ClientResult<ElevatedRun>(allow ? ElevatedRun{true, 0, 0} : ElevatedRun{});
    });
    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE(r.has_value());
    CHECK(r->hklm_pending);  // odmowa w oknie UAC: baza czeka na ponowienie
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(true));
    REQUIRE(calls.size() == 2);
    CHECK(calls[0] == "reg");
    CHECK(calls[1] == "sdb goggame.sdb {396435cd-b11c-428d-91d1-d62966feb7ba}");

    allow = true;
    const auto again = e.fin.finalize("gog:1001", e.info());
    REQUIRE(again.has_value());
    CHECK_FALSE(again->hklm_pending);
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(false));
    REQUIRE(calls.size() == 3);  // tylko baza, HKLM już zapisane

    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(std::ranges::count(calls,
                             std::string("sdb-u goggame.sdb {396435cd-b11c-428d-91d1-d62966feb7ba}")) == 1);
}

TEST_CASE("GogFinalizer 5c-35: flagi zgodnosci z .info w HKCU od razu i HKLM w sesji, cofane",
          "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.info",
         R"({"playTasks":[{"type":"FileTask","path":"game.exe","compatibilityFlags":"WIN98 RUNASADMIN"}]})");
    std::vector<RegValue> hklm;
    e.fin.set_reg_importer(
        [&](const std::vector<RegValue>& values, bool remove,
            const std::vector<RegValue>& keys) -> std::optional<ClientResult<ElevatedRun>> {
            if (!remove) {
                hklm = values;
            }
            CHECK(std::ranges::none_of(keys, [](const RegValue& k) { return k.subkey == kLayersKey; }));
            return ClientResult<ElevatedRun>(ElevatedRun{true, 0, 0});
        });
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    const std::string exe = es::common::utf8_of((e.app / "game.exe").lexically_normal().make_preferred());
    RegValue where{RegHive::hkcu, std::string(kLayersKey), exe};
    const auto user = e.reg.read(where);
    REQUIRE(user.has_value());
    CHECK(user->data == "WIN98");
    CHECK(std::ranges::count_if(hklm, [&](const RegValue& v) {
              return v.subkey == kLayersKey && v.name == exe && v.data == "WIN98";
          }) == 1);
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK_FALSE(e.reg.read(where).has_value());
    CHECK(std::ranges::none_of(e.reg.removed_keys, [](const std::string& k) { return k == kLayersKey; }));
}

TEST_CASE(
    "GogFinalizer 5c-35d: delRegistry jak EmustartNXT - wartosc usunieta, przywracana przy odinstalowaniu",
    "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script", R"({"actions":[
  {"install":{"action":"delRegistry","arguments":{"root":"HKLM","subkey":"SOFTWARE\\BioWare\\Dragon Age","valueName":"Path"}}},
  {"install":{"action":"delRegistry","arguments":{"root":"HKEY_CURRENT_USER","subkey":"Software\\Gra","valueName":"Old"}}},
  {"install":{"action":"delRegistry","arguments":{"root":"HKEY_CURRENT_USER","saveGameData":true,"subkey":"Software/Playdead/INSIDE"}}},
  {"install":{"action":"delRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra","valueName":"X","valueData":"x"}}},
  {"install":{"action":"delRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra","valueName":"X"}}},
  {"install":{"action":"delRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra","valueName":"Y"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Gra","valueName":"Y","valueData":"y"}}}
]})");
    e.reg.values["hklm|SOFTWARE\\BioWare\\Dragon Age|Path"] = {
        RegHive::hklm, R"(SOFTWARE\BioWare\Dragon Age)", "Path", RegType::sz, "origin", false};
    e.reg.values["hkcu|Software\\Gra|Old"] = {RegHive::hkcu, R"(Software\Gra)", "Old",
                                              RegType::sz,   "stara",           false};

    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    CHECK_FALSE(e.reg.values.contains("hkcu|Software\\Gra|Old"));
    REQUIRE(e.imports.size() == 2);  // zapisy, potem usunięcia (w sesji: jedno okno UAC)
    CHECK(e.imports[0].find("\"Y\"=\"y\"") != std::string::npos);  // późniejszy zapis wygrywa
    CHECK(e.imports[0].find("\"X\"") == std::string::npos);        // późniejsze usunięcie wygrywa
    CHECK(e.imports[1].find("\"Path\"=-") != std::string::npos);
    CHECK(e.imports[1].find("\"X\"=-") != std::string::npos);
    CHECK(e.imports[1].find("\"Y\"") == std::string::npos);
    CHECK(e.imports[1].find("INSIDE") == std::string::npos);  // dane gracza zostają
    CHECK(e.imports[1].find("[-") == std::string::npos);      // cały klucz nie jest kasowany

    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(e.reg.values.at("hkcu|Software\\Gra|Old").data == "stara");
    REQUIRE(e.imports.size() >= 3);
    const bool restored = std::ranges::any_of(
        e.imports, [](const std::string& s) { return s.find("\"Path\"=\"origin\"") != std::string::npos; });
    CHECK(restored);
}

TEST_CASE("GogFinalizer 5c-39: uszkodzony JSON i zly hex w bazie nie rzucaja wyjatku",
          "[fast][client][gog]") {
    Env e;
    // Wstawiamy ręcznie krok `done` oraz uszkodzony krok `hklm` (nie-JSON) i drugi z uszkodzonym hexem.
    auto stmt = e.db.prepare(
        "INSERT INTO finalize_steps(package_id, idx, kind, args_json, undo_json, needs_uac, "
        "state) VALUES ('gog:1001', 1, 'done', '{}', '{}', 0, 'done'), "
        "('gog:1001', 2, 'hklm', 'nie-json', '{}', 1, 'pending'), "
        "('gog:1001', 3, 'hklm', "
        "'[{\"hive\":\"hklm\",\"subkey\":\"Software\\\\Gra\",\"name\":\"b\",\"type\":3,"
        "\"data\":\"ZZ\",\"wow64\":true}]', '{}', 1, 'pending')");
    REQUIRE(stmt.has_value());
    REQUIRE(stmt->step().has_value());
    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE(r.has_value());
}

TEST_CASE("GogFinalizer 5c-43: admin Execute (removesdb) wykonuje sie przed installSDB",
          "[fast][client][gog]") {
    Env e;
    spit(e.app / "fix.sdb", "sdb");
    spit(e.app / "removesdb.exe", "exe");
    spit(e.app / "goggame-1001.script", R"({"actions":[
        {"install":{"action":"installSDB","arguments":{"sdbFile":"{app}\\fix.sdb","GUID":"{11111111-2222-3333-4444-555555555555}"}}},
        {"install":{"action":"Execute","arguments":{"executable":"{app}\\removesdb.exe","runAsAdmin":"true"}}}
    ]})");
    std::vector<std::string> order;
    e.fin.set_op_runner([&](const AdminOp&) -> ClientResult<ElevatedRun> {
        order.push_back("op");
        return ElevatedRun{true, 0};
    });
    e.fin.set_sdb_runner(
        [&](const fs::path&, const std::string&, bool remove) -> std::optional<ClientResult<ElevatedRun>> {
            order.push_back(remove ? "sdb:uninstall" : "sdb:install");
            return ClientResult<ElevatedRun>{ElevatedRun{true, 0}};
        });
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    REQUIRE(order.size() == 2);
    CHECK(order[0] == "op");
    CHECK(order[1] == "sdb:install");
}

TEST_CASE("8-106: awaria w trakcie wpisow HKLM nie gubi poprzednich wartosci", "[fast][client][gog]") {
    Env e;
    spit(e.app / "goggame-1001.script", R"({"actions":[
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Path","valueData":"{app}"}}}
]})");
    auto& value = e.reg.values["hklm|Software\\Wydawca\\Gra|Path"];
    value = {RegHive::hklm, R"(Software\Wydawca\Gra)", "Path", RegType::sz, "stara", false};
    e.allow_uac = false;  // krok zapisany, rejestr bez zmian
    REQUIRE(e.fin.finalize("gog:1001", e.info()).value().hklm_pending);
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(e.imports.empty());  // niczego nie zapisano, więc nie ma o co pytać

    // 8-118: wiersz sprzed 8-106 nie zna stanu rejestru, a taka sama wartość należy do innego programu.
    REQUIRE(e.fin.finalize("gog:1001", e.info()).value().hklm_pending);
    REQUIRE(e.db.execute("UPDATE finalize_steps SET undo_json = '{}' WHERE kind = 'hklm'").has_value());
    value.data = e.app.string();
    e.allow_uac = true;
    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK(e.imports.empty());
    e.allow_uac = false;
    value.data = "stara";

    REQUIRE(e.fin.finalize("gog:1001", e.info()).value().hklm_pending);
    e.allow_uac = true;
    value.data = e.app.string();  // rejestr zmieniony, a program padł przed oznaczeniem kroku
    REQUIRE(e.db.execute("DELETE FROM finalize_steps WHERE kind = 'done'").has_value());
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    CHECK(std::ranges::any_of(e.imports, [](const std::string& reg) {
        return reg.find("\"Path\"=\"stara\"") != std::string::npos;
    }));
}

TEST_CASE("8-118: ponowione ustawienia po aktualizacji nie cofaja zmian gracza", "[fast][client][gog]") {
    Env e;
    const auto script = [](const std::string& more) {
        return R"({"actions":[
  {"install":{"action":"supportData","arguments":{"source":"{app}/cfg","target":"{userdocs}/Gra","type":"folder"}}},
  {"install":{"action":"supportData","arguments":{"source":"{app}/cfg","target":"{app}/ust","type":"folder"}}})" +
               more + "]}";
    };
    spit(e.app / "goggame-1001.script", script(""));
    spit(e.app / "cfg" / "a.cfg", "a");
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    const fs::path docs = e.user.documents / "Gra";
    spit(docs / "ro.ini", "[Path]\r\nDir=\r\n");
    REQUIRE(SetFileAttributesW((docs / "ro.ini").c_str(), FILE_ATTRIBUTE_READONLY) != 0);

    REQUIRE(e.fin.before_update("gog:1001", e.info()).has_value());
    spit(e.app / "cfg" / "a.cfg", "b");
    spit(e.app / "goggame-1001.script", script(R"(,
  {"install":{"action":"setIni","arguments":{"filename":"{userdocs}/Gra/ro.ini","section":"Path","keyName":"Dir","keyValue":"C"}}},
  {"install":{"action":"supportData","arguments":{"source":"{app}/nie_ma.cfg","target":"{app}/x.cfg","type":"file"}}})"));
    const auto first = e.fin.after_update("gog:1001", e.info());
    REQUIRE_FALSE(first.has_value());
    CHECK(first.error().message.find("nie_ma.cfg") !=
          std::string::npos);  // plik tylko do odczytu nie zatrzymał
    CHECK(slurp(docs / "ro.ini").find("Dir=C") != std::string::npos);
    CHECK((GetFileAttributesW((docs / "ro.ini").c_str()) & FILE_ATTRIBUTE_READONLY) != 0);
    CHECK(slurp(docs / "a.cfg") == "b");
    CHECK(slurp(e.app / "ust" / "a.cfg") == "b");

    spit(docs / "a.cfg", "gracz");
    spit(e.app / "ust" / "a.cfg", "gracz");
    REQUIRE_FALSE(e.fin.after_update("gog:1001", e.info()).has_value());
    CHECK(slurp(docs / "a.cfg") == "gracz");
    CHECK(slurp(e.app / "ust" / "a.cfg") == "gracz");
    SetFileAttributesW((docs / "ro.ini").c_str(), FILE_ATTRIBUTE_NORMAL);  // sprzątanie katalogu testu
}

TEST_CASE("8-109: po aktualizacji tylko nowe kroki, pliki gracza zostaja, cofniecie calosci",
          "[fast][client][gog]") {
    Env e;
    const auto script = [](const std::string& more) {
        return R"({"actions":[
  {"install":{"action":"supportData","arguments":{"source":"{app}/cfg","target":"{userdocs}/Gra","type":"folder"}}},
  {"install":{"action":"setIni","arguments":{"filename":"{app}/gra.ini","section":"Path","keyName":"Dir","keyValue":"C"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Wydawca\\Gra","valueName":"Stara","valueData":"1"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Stara","valueData":"1"}}})" +
               more + "]}";
    };
    spit(e.app / "goggame-1001.script", script(""));
    spit(e.app / "gra.ini", "[Path]\r\nDir=\r\n");
    spit(e.app / "cfg" / "gracz.cfg", "a");
    spit(e.app / "cfg" / "bez_zmian.cfg", "a");
    spit(e.app / "cfg" / "usuniety.cfg", "a");
    REQUIRE(e.fin.finalize("gog:1001", e.info()).has_value());
    REQUIRE(e.imports.size() == 1);
    const fs::path docs = e.user.documents / "Gra";
    spit(docs / "gracz.cfg", "ustawienia gracza");
    fs::remove(docs / "usuniety.cfg");

    REQUIRE(e.fin.before_update("gog:1001", e.info()).has_value());
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(true));  // awaria tutaj: resztę zrobi GRAJ
    spit(e.app / "goggame-1001.script", script(R"(,
  {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Wydawca\\Gra","valueName":"Nowa","valueData":"2"}}},
  {"install":{"action":"setRegistry","arguments":{"root":"HKLM","subkey":"Software\\Wydawca\\Gra","valueName":"Nowa","valueData":"2"}}})"));
    spit(e.app / "gra.ini", "[Path]\r\nDir=\r\n[Nowe]\r\n");
    for (const char* name : {"gracz.cfg", "bez_zmian.cfg", "usuniety.cfg", "nowy.cfg"}) {
        spit(e.app / "cfg" / name, "b");
    }
    REQUIRE(e.fin.after_update("gog:1001", e.info()).has_value());
    CHECK(e.imports.size() == 1);  // w tle bez okna Windows
    CHECK(slurp(e.app / "gra.ini").find("Dir=C") != std::string::npos);
    CHECK(slurp(docs / "gracz.cfg") == "ustawienia gracza");
    CHECK(slurp(docs / "bez_zmian.cfg") == "b");
    CHECK(slurp(docs / "nowy.cfg") == "b");
    CHECK_FALSE(fs::exists(docs / "usuniety.cfg"));
    CHECK(e.reg.values.contains("hkcu|Software\\Wydawca\\Gra|Nowa"));
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(true));

    const auto r = e.fin.finalize("gog:1001", e.info());
    REQUIRE(r.has_value());
    CHECK_FALSE(r->hklm_pending);
    REQUIRE(e.imports.size() == 2);
    CHECK(e.imports.back().find("\"Nowa\"") != std::string::npos);
    CHECK(e.imports.back().find("\"Stara\"") == std::string::npos);
    CHECK(e.fin.state("gog:1001").value() == std::optional<bool>(false));

    REQUIRE(e.fin.undo("gog:1001", e.app).has_value());
    CHECK_FALSE(e.reg.values.contains("hkcu|Software\\Wydawca\\Gra|Nowa"));
    CHECK_FALSE(e.reg.values.contains("hkcu|Software\\Wydawca\\Gra|Stara"));
}
