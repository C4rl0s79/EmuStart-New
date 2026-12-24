// Cytowanie argv (sprawdzane przez CommandLineToArgvW) i czekanie na całe drzewo procesów gry.
#include "es/cli/infra/process.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>
// Po windows.h: shellapi korzysta z jego typów.
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <random>

using namespace es::cli::infra;
namespace fs = std::filesystem;

namespace {

std::vector<std::wstring> split(const std::wstring& cmdline) {
    int n = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdline.c_str(), &n);
    std::vector<std::wstring> out(argv, argv + n);
    LocalFree(static_cast<HLOCAL>(argv));
    return out;
}

}  // namespace

TEST_CASE("quote_argv: CommandLineToArgvW odtwarza argumenty", "[fast][client]") {
    const std::wstring bs(1, L'\x5C');  // ukośnik wsteczny
    const std::vector<std::wstring> args{
        L"C:" + bs + L"Gry" + bs + L"gra.exe",
        L"zwykly",
        L"ze spacja",
        L"",
        L"cudzy\"slow",
        L"koncowy" + bs,
        L"koncowy ze spacja" + bs,
        bs + bs + L"\"" + bs,
        L"a" + bs + bs + L"b",
        L"tab\tulator",
        L"%PATH%",  // R4-08: znaki powłoki przechodzą dosłownie (bez cmd.exe)
        L"a^b&c|d",
        L"x & del y",
    };
    CHECK(split(quote_argv(args)) == args);
}

TEST_CASE("GameProcess: czeka na potomka, ktory zyje dluzej niz rodzic", "[fast][client]") {
    const fs::path dir = fs::temp_directory_path() / ("es proc " + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    const fs::path marker = dir / "znacznik z spacja.txt";
    auto p = GameProcess::start(ES_LAUNCH_PROBE, {marker.wstring(), L"a b", L"c\"d"}, dir);
    REQUIRE(p.has_value());
    CHECK(p->wait(std::chrono::seconds(20)).value());
    std::wifstream in(marker);
    std::wstring got;
    std::getline(in, got);
    CHECK(got == L"a b|c\"d|");
    in.close();

    auto quick = GameProcess::start(ES_LAUNCH_PROBE, {(dir / "drugi.txt").wstring()}, dir);
    REQUIRE(quick.has_value());
    CHECK_FALSE(quick->wait(std::chrono::milliseconds(50)).value());  // potomek jeszcze śpi: limit, nie błąd
    CHECK(quick->wait(std::chrono::seconds(20)).value());
    CHECK(fs::exists(dir / "drugi.txt"));

    // 6b-21: procesy gry i siłowe zakończenie całego drzewa.
    auto killed = GameProcess::start(ES_LAUNCH_PROBE, {(dir / "trzeci.txt").wstring()}, dir);
    REQUIRE(killed.has_value());
    CHECK_FALSE(killed->pids().empty());
    killed->terminate();
    CHECK(killed->wait(std::chrono::seconds(20)).value());
    CHECK(killed->pids().empty());
    CHECK_FALSE(fs::exists(dir / "trzeci.txt"));

    CHECK_FALSE(GameProcess::start(dir / "brak.exe", {}, dir).has_value());

    // 6b-22: dodatkowa zmienna trafia do gry, reszta środowiska zostaje.
    std::ofstream(dir / "env.bat") << "@echo %ES_PAD%-%SystemRoot%> env.txt\r\n";
    auto with_env = GameProcess::start(dir / "env.bat", {}, dir, {{L"ES_PAD", L"0x054c/0x0ce6"}});
    REQUIRE(with_env.has_value());
    CHECK(with_env->wait(std::chrono::seconds(20)).value());
    std::ifstream env_file(dir / "env.txt");
    std::string line;
    std::getline(env_file, line);
    CHECK(line.starts_with("0x054c/0x0ce6-"));
    CHECK_FALSE(line.contains('%'));
    env_file.close();
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("GameProcess 5c-35d: zadanie .bat przez cmd.exe, & w sciezce, cudzyslow i % odrzucone",
          "[fast][client]") {
    const fs::path dir =
        fs::temp_directory_path() / ("es bat & gra " + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    std::ofstream(dir / "start gry.bat") << "@echo off\r\n> \"%~dp0wynik.txt\" echo %*\r\n";
    auto p = GameProcess::start(dir / "start gry.bat", {L"a b", L"c&d", L"x^y<z>"}, dir);
    REQUIRE(p.has_value());
    CHECK(p->wait(std::chrono::seconds(20)).value());
    CHECK_FALSE(fs::exists(dir / "z"));  // `>` w cudzysłowie: bez przekierowania
    std::ifstream in(dir / "wynik.txt");
    std::string got;
    std::getline(in, got);
    CHECK(got == R"("a b" "c&d" "x^y<z>")");  // argumenty doszły w całości, w cudzysłowie
    in.close();
    for (const wchar_t* bad : {L"%PATH%", L"q\"", L"a\r\nb"}) {
        CHECK_FALSE(GameProcess::start(dir / "start gry.bat", {bad}, dir).has_value());
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("7-16: program uruchomiony z folderu", "[fast][client]") {
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const fs::path dir = fs::path(self).parent_path();
    CHECK(es::cli::infra::running_under(dir));
    CHECK(es::cli::infra::running_under(dir.parent_path()));
    CHECK_FALSE(es::cli::infra::running_under(dir / "nie-ma"));
    CHECK_FALSE(es::cli::infra::running_under(fs::path(dir.wstring().substr(0, dir.wstring().size() - 1))));
}
