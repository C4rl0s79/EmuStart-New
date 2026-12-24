// es-launcher: podmiana programu klienta (8-1). Uruchamia go klient z kopii w `<root>/update/run`:
//   --apply [argumenty klienta]     podmienia pliki po zamknięciu klienta
//   --recover [argumenty klienta]   cofa podmianę przerwaną np. zanikiem prądu
// Uruchomiony wprost z folderu programu dokańcza przerwane cofanie albo włącza klienta.
#include "es/cli/infra/process.hpp"
#include "es/cli/infra/self_update.hpp"
#include "es/common/version.hpp"

#include <windows.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace infra = es::cli::infra;
namespace fs = std::filesystem;

namespace {

// Żaden klient z tego folderu nie działa (także drugi, uruchomiony obok): baza i pliki są wolne.
bool clients_closed(const fs::path& root) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!infra::FileLock::take(root, infra::FileLock::Kind::client)) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

bool trial(const fs::path& root, std::vector<std::wstring> args) {
    args.emplace_back(infra::kPostUpdateArg);
    auto client = infra::GameProcess::start(root / "es-client.exe", args, root);
    if (!client) {
        return false;
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (std::chrono::steady_clock::now() < end) {
        const auto ended = client->wait(std::chrono::milliseconds(250));
        if (infra::update_confirmed(root)) {
            return true;
        }
        if (!ended || *ended) {
            break;
        }
    }
    client->terminate();
    std::ignore = client->wait(std::chrono::seconds(10));  // cofanie i tak czeka na zwolnienie plików
    return false;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::vector<std::wstring> args(argv + 1, argv + argc);
    if (!args.empty() && args[0] == L"--version") {
        std::cout << "es-launcher " << es::common::kVersion << '\n';
        return 0;
    }
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const fs::path run = fs::path(self).parent_path();
    if (run.filename() != "run" || run.parent_path().filename() != "update") {
        // Uruchomiony przez gracza obok klienta: ratunek, gdy po przerwanej podmianie klient się nie ładuje.
        return infra::start_recovery(run, args) || infra::GameProcess::start(run / "es-client.exe", args, run)
                   ? 0
                   : 5;
    }
    const fs::path root = run.parent_path().parent_path();
    const bool apply = !args.empty() && args[0] == L"--apply";
    if (!apply && (args.empty() || args[0] != L"--recover")) {
        return 2;
    }
    const auto lock = infra::FileLock::take(root, infra::FileLock::Kind::update);
    if (!lock) {
        return 3;
    }
    if (!clients_closed(root)) {
        return 4;  // klient dalej działa: niczego nie podmieniamy
    }
    const std::vector<std::wstring> client_args(args.begin() + 1, args.end());
    const auto outcome = apply ? infra::apply_update(root, [&] { return trial(root, client_args); })
                               : infra::recover_update(root);
    if (outcome == infra::UpdateOutcome::installed) {
        return 0;
    }
    if (outcome == infra::UpdateOutcome::incomplete) {
        // Bez startu klienta: to, co by zapisał, zniknęłoby przy ponownym cofnięciu.
        MessageBoxW(nullptr,
                    L"Nie udało się przywrócić wszystkich plików programu, bo coś je blokuje. "
                    L"Uruchom komputer ponownie i włącz EmuStart jeszcze raz: dokończy przywracanie. "
                    L"Gry i zapisy są bezpieczne.",
                    L"EmuStart", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        return 6;
    }
    // Poprzednia wersja; argument, bo blokada trwa do końca launchera.
    std::vector<std::wstring> back = client_args;
    back.emplace_back(infra::kPostUpdateArg);
    return infra::GameProcess::start(root / "es-client.exe", back, root) ? 1 : 5;
}
