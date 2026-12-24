#pragma once

// Uruchamianie gry (ARCHITECTURE §6.7): `CreateProcessW` z jawnym `lpApplicationName`, argv cytowanym według
// reguł `CommandLineToArgvW`, bez powłoki i bez podniesienia. Proces w Job Object z `BREAKAWAY_OK`; koniec
// gry = brak procesów w zadaniu (całe drzewo). Nic tu nie czyta tytułów okien (T-83).
// Wyjątek (5c-37): gdy Windows wymaga podniesienia (`ERROR_ELEVATION_REQUIRED` — flaga zgodności trybu
// starszego Windows albo manifest gry), gra startuje przez `ShellExecuteEx` „runas” z oknem UAC, jak skrót
// GOG; koniec gry = koniec tego procesu (proces z podniesieniem nie trafia do Job Object klienta).
// Zadanie `.bat`/`.cmd` (5c-35d, jak EmustartNXT): `System32\cmd.exe /d /s /c ""<skrypt>" "<arg>" …"`, każdy
// element w cudzysłowie (`&|<>^` dosłownie); `"`, `%` i nowa linia w ścieżce lub argumentach → błąd (R4-08).

#include "es/cli/infra/package_files.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace es::cli::infra {

// Wiersz poleceń, który `CommandLineToArgvW` rozbije dokładnie na `args`.
[[nodiscard]] std::wstring quote_argv(const std::vector<std::wstring>& args);

// Argumenty `cmd.exe` dla skryptu `.bat`/`.cmd` (5c-35e, wspólne dla startu gry i kroku administratora):
// `/d /v:off /s /c "<skrypt> <arg> …"`. Ścieżka skryptu zawsze w cudzysłowie, argument tylko gdy pusty albo
// ze spacją lub `&|<>^(),;=` (wtedy cmd czyta je dosłownie, a `if "%1"==-x` dalej działa). `"`, `%` albo nowa
// linia w którymkolwiek elemencie → brak wyniku (R4-08).
[[nodiscard]] std::optional<std::wstring> script_args(const std::vector<std::wstring>& argv);

// Zmienne środowiska dopisane tylko uruchamianemu programowi: nazwa i wartość.
using EnvVars = std::vector<std::pair<std::wstring, std::wstring>>;

class GameProcess {
public:
    // `exe` i `cwd` bezwzględne; `args` bez nazwy programu. Start z podniesieniem nie przekazuje `env`.
    [[nodiscard]] static FileResult<GameProcess> start(const std::filesystem::path& exe,
                                                       const std::vector<std::wstring>& args,
                                                       const std::filesystem::path& cwd,
                                                       const EnvVars& env = {});
    GameProcess(GameProcess&& other) noexcept;
    GameProcess& operator=(GameProcess&& other) noexcept;
    GameProcess(const GameProcess&) = delete;
    GameProcess& operator=(const GameProcess&) = delete;
    // Zamyka uchwyty; gra działa dalej (zamknięcie klienta jej nie kończy).
    ~GameProcess();

    // true = w zadaniu nie ma już procesów, false = limit czasu; błąd Windows osobno (nie limit czasu,
    // PROC-002).
    [[nodiscard]] FileResult<bool> wait(std::chrono::milliseconds timeout);
    // Procesy gry (całe drzewo) i ich natychmiastowe zakończenie.
    [[nodiscard]] std::vector<std::uint32_t> pids() const;
    void terminate() noexcept;

private:
    GameProcess(void* job, void* port) noexcept : job_(job), port_(port) {}
    [[nodiscard]] static FileResult<GameProcess> start_elevated(const std::filesystem::path& exe,
                                                                const std::vector<std::wstring>& args,
                                                                const std::filesystem::path& cwd);
    void close() noexcept;

    void* job_ = nullptr;
    void* port_ = nullptr;
    void* process_ = nullptr;  // start z podniesieniem: uchwyt procesu gry
    bool finished_ = false;
};

// Czy działa program z tego folderu albo jego podfolderów.
[[nodiscard]] bool running_under(const std::filesystem::path& dir);

}  // namespace es::cli::infra
