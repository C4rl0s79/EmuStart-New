// es-launcher: podmiana programu klienta (8-1) albo serwera (8-3). Uruchamia go program z kopii w
// `update/run` (klient) lub `server-update/run` (serwer):
//   --apply [argumenty programu]     podmienia pliki po zamknięciu programu
//   --recover [argumenty programu]   cofa podmianę przerwaną np. zanikiem prądu
// Uruchomiony wprost z folderu programu dokańcza przerwane cofanie albo włącza program.
#include "es/cli/infra/process.hpp"
#include "es/common/version.hpp"
#include "es/update/self_update.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace update = es::update;
namespace fs = std::filesystem;
using es::cli::infra::GameProcess;

namespace {

// Żaden program z tego folderu nie działa (także drugi, uruchomiony obok): baza i pliki są wolne.
bool closed(const update::Installation& in) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!update::FileLock::take(in.running_lock)) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

// `limit` puste = próba trwa, dopóki program działa.
bool trial(const update::Installation& in, std::vector<std::wstring> args,
           std::optional<std::chrono::seconds> limit) {
    args.emplace_back(update::kPostUpdateArg);
    auto program = GameProcess::start(in.root / in.exe, args, in.root);
    if (!program) {
        return false;
    }
    const auto begin = std::chrono::steady_clock::now();
    while (!limit || std::chrono::steady_clock::now() < begin + *limit) {
        const auto ended = program->wait(std::chrono::milliseconds(250));
        if (update::update_confirmed(in)) {
            return true;
        }
        if (!ended || *ended) {
            break;
        }
    }
    program->terminate();
    std::ignore = program->wait(std::chrono::seconds(10));  // cofanie i tak czeka na zwolnienie plików
    return false;
}

// Uruchomiony przez użytkownika obok programu: ratunek, gdy po przerwanej podmianie program się nie ładuje.
int run_directly(const fs::path& root, const std::vector<std::wstring>& args) {
    const auto client = update::client_at(root);
    const auto server = update::server_at(root);
    if (update::start_recovery(client, args) || update::start_recovery(server, args)) {
        return 0;
    }
    std::error_code ec;
    const auto& in = fs::exists(root / client.exe, ec) ? client : server;
    return update::start_program(root / in.exe, args, root) ? 0 : 5;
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
    const fs::path root = run.parent_path().parent_path();
    const bool is_server = run == update::server_at(root).dir / "run";
    const auto in = is_server ? update::server_at(root) : update::client_at(root);
    if (run != in.dir / "run") {
        return run_directly(run, args);
    }
    const bool apply = !args.empty() && args[0] == L"--apply";
    if (!apply && (args.empty() || args[0] != L"--recover")) {
        return 2;
    }
    const auto lock = update::FileLock::take(in.update_lock);
    if (!lock) {
        return 3;
    }
    const std::vector<std::wstring> program_args(args.begin() + 1, args.end());
    // Argument, bo blokada trwa do końca launchera.
    std::vector<std::wstring> back = program_args;
    back.emplace_back(update::kPostUpdateArg);
    if (!closed(in)) {
        if (is_server) {  // drugi serwer z tego folderu; ten, który się zamknął, ma dalej działać
            update::abandon_update(in);
            std::ignore = update::start_program(root / in.exe, back, root);
        }
        return 4;  // niczego nie podmieniamy
    }
    // Serwer przed zmianą układu robi kopię bazy, co bywa długie; przerywa go tylko użytkownik.
    const auto limit = is_server ? std::nullopt : std::optional(std::chrono::seconds(120));
    const auto outcome = apply ? update::apply_update(in, [&] { return trial(in, program_args, limit); })
                               : update::recover_update(in);
    if (outcome == update::UpdateOutcome::installed) {
        return 0;
    }
    if (outcome == update::UpdateOutcome::incomplete) {
        // Bez startu programu: to, co by zapisał, zniknęłoby przy ponownym cofnięciu.
        if (std::ranges::find(program_args, L"--headless") == program_args.end()) {
            MessageBoxW(nullptr,
                        L"Nie udało się przywrócić wszystkich plików programu, bo coś je blokuje. "
                        L"Uruchom komputer ponownie i włącz EmuStart jeszcze raz: dokończy przywracanie. "
                        L"Gry i zapisy są bezpieczne.",
                        is_server ? L"EmuStart Server" : L"EmuStart",
                        MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        }
        return 6;
    }
    return update::start_program(root / in.exe, back, root) ? 1 : 5;
}
