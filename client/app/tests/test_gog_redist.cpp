// Instalatory redist GOG (ADR 0010): tablica argumentów, wybór instalatora, kody wyjścia, allowlista i
// prawdziwe sprawdzenie podpisu na niepodpisanym pliku (odrzucenie bez okna UAC).
#include "server_fixture.hpp"

#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/gog_redist.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace es::cli::app;
using es_cli_test::Dir;
namespace fs = std::filesystem;

TEST_CASE("GOG redist: argumenty z tablicy, kody sukcesu, allowlista", "[fast][client][gog]") {
    CHECK(redist_arguments("MSVC2017") == std::optional<std::wstring>(L"/install /quiet /norestart"));
    CHECK(redist_arguments("MSVC2017_x64") == redist_arguments("MSVC2017"));
    CHECK(redist_arguments("msvc2008") == std::optional<std::wstring>(L"/q"));
    CHECK(redist_arguments("DirectX") == std::optional<std::wstring>(L"/silent"));
    CHECK_FALSE(redist_arguments("ISI").has_value());  // interpreter skryptów GOG: nie uruchamiany
    CHECK(redist_arguments("PhysX") == std::optional<std::wstring>(L"-s"));
    CHECK(redist_arguments("XNA4").has_value());
    CHECK_FALSE(redist_arguments("").has_value());

    CHECK(redist_exit_ok(0));
    CHECK(redist_exit_ok(3010));
    CHECK(redist_exit_ok(1638));
    CHECK_FALSE(redist_exit_ok(1));
    CHECK_FALSE(redist_exit_ok(1602));  // anulowane przez użytkownika

    CHECK(trusted_signer("Microsoft Corporation"));
    CHECK_FALSE(trusted_signer("microsoft corporation"));  // dokładna nazwa
    CHECK_FALSE(trusted_signer("Microsoft Corporation Fake"));
    CHECK_FALSE(known_sha256("MSVC2017", std::string(64, '0')));
}

TEST_CASE("GOG redist: dokladnie jeden instalator .exe w katalogu zaleznosci", "[fast][client][gog]") {
    Dir d;
    const auto put = [&](const fs::path& rel) {
        fs::create_directories((d.path / rel).parent_path());
        std::ofstream(d.path / rel) << "x";
    };
    CHECK_FALSE(redist_installer(d.path).has_value());
    put("__redist/MSVC2017/readme.txt");
    CHECK_FALSE(redist_installer(d.path).has_value());
    put("__redist/MSVC2017/vcredist_x86.EXE");
    CHECK(redist_installer(d.path) == d.path / "__redist" / "MSVC2017" / "vcredist_x86.EXE");
    put("__redist/MSVC2017/inny.exe");
    CHECK_FALSE(redist_installer(d.path).has_value());  // dwa: nie zgadujemy
    CHECK_FALSE(redist_installer(d.path / "brak").has_value());
    Dir x;
    fs::create_directories(x.path / "__redist" / "XNA");
    std::ofstream(x.path / "__redist" / "XNA" / "xnafx40_redist.msi") << "x";
    CHECK(redist_installer(x.path) == x.path / "__redist" / "XNA" / "xnafx40_redist.msi");
}

TEST_CASE("GOG redist: niepodpisany instalator odrzucony przed UAC", "[fast][client][gog]") {
    Dir d;
    const fs::path exe = d.path / "vcredist_x86.exe";
    std::ofstream(exe, std::ios::binary) << "MZ bez podpisu";  // nie PE z podpisem: WinVerifyTrust odrzuca
    const RedistOutcome out = run_redist_checked(exe, L"/q", "MSVC2017");
    CHECK(out.kind == RedistOutcome::Kind::rejected);
    CHECK(out.note.find("brak lub nieważny") != std::string::npos);
    CHECK(out.note.find("sha256: ") != std::string::npos);
    CHECK(run_redist_checked(d.path / "brak.exe", L"/q", "MSVC2017").kind == RedistOutcome::Kind::failed);
    const fs::path msi = d.path / "xnafx40_redist.msi";
    std::ofstream(msi, std::ios::binary) << "nie msi";
    CHECK(run_redist_checked(msi, L"", "XNA4").kind == RedistOutcome::Kind::rejected);  // przed msiexec i UAC
}
