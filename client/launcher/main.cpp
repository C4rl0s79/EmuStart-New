// es-launcher: podmiana programu klienta (8-1). Uruchamia go klient z kopii w `<root>/update/run`:
//   --apply <pid klienta> [argumenty klienta]   podmienia pliki po zamknięciu klienta
//   --recover [argumenty klienta]               cofa podmianę przerwaną np. zanikiem prądu
#include "es/cli/infra/process.hpp"
#include "es/cli/infra/self_update.hpp"
#include "es/common/version.hpp"

#include <windows.h>

#include <chrono>
#include <iostream>
#include <string>
#include <tuple>
#include <vector>

namespace infra = es::cli::infra;
namespace fs = std::filesystem;

namespace {

bool wait_for_exit(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (h == nullptr) {
        return true;  // już się zamknął
    }
    const bool ended = WaitForSingleObject(h, 60'000) == WAIT_OBJECT_0;
    CloseHandle(h);
    return ended;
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
    if (args.empty() || args[0] == L"--version") {
        std::cout << "es-launcher " << es::common::kVersion << '\n';
        return 0;
    }
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const fs::path run = fs::path(self).parent_path();
    if (run.filename() != "run" || run.parent_path().filename() != "update") {
        return 2;
    }
    const fs::path root = run.parent_path().parent_path();
    const bool apply = args[0] == L"--apply" && args.size() >= 2;
    if (!apply && args[0] != L"--recover") {
        return 2;
    }
    const auto lock = infra::UpdateLock::take(root);
    if (!lock) {
        return 3;
    }
    if (apply && !wait_for_exit(std::wcstoul(args[1].c_str(), nullptr, 10))) {
        return 4;  // klient dalej działa: niczego nie podmieniamy
    }
    const std::vector<std::wstring> client_args(args.begin() + (apply ? 2 : 1), args.end());
    const auto outcome = apply ? infra::apply_update(root, [&] { return trial(root, client_args); })
                               : infra::recover_update(root);
    if (outcome == infra::UpdateOutcome::installed) {
        return 0;
    }
    // Poprzednia wersja; argument, bo blokada trwa do końca launchera.
    std::vector<std::wstring> back = client_args;
    back.emplace_back(infra::kPostUpdateArg);
    return infra::GameProcess::start(root / "es-client.exe", back, root) ? 1 : 5;
}
