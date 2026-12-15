#pragma once

// Akcja `Execute` skryptów gier GOG (5c-35), port EmustartNXT `gogexec.py` i `gogadmin.py`. Krótkie skrypty
// `.cmd` z typowymi poleceniami tłumaczone na własne kroki, które odinstalowanie umie cofnąć:
//   `REG ADD` HKLM/HKCU\Software → wartość rejestru, `netsh … add rule` → reguła zapory, `regsvr32 /s` →
//   rejestracja filtra z katalogu gry, `DISM … DirectPlay` → składnik Windows, `sdbinst -u <plik>` →
//   usunięcie starej bazy zgodności. Skrypt z innym poleceniem i programy `.exe` uruchamiane bez zmian (krok
//   `exec`): z `runAsAdmin` w sesji UAC, bez — od razu. Tylko pliki z katalogu gry.

#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/gog_script.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Krok z prawami administratora (albo `exec` bez nich). Pola zależne od rodzaju.
struct AdminOp {
    enum class Kind { firewall_add, firewall_remove, regsvr, unregsvr, feature, sdb_remove_file, exec };
    Kind kind = Kind::exec;
    std::string name;  // firewall_*: nazwa reguły; feature: składnik (`DirectPlay`)
    std::filesystem::path
        file;          // firewall_add: program; regsvr/unregsvr: plik; sdb_remove_file; exec: program
    std::string args;  // exec: argumenty
    std::filesystem::path cwd;   // exec: katalog roboczy
    std::filesystem::path root;  // exec: katalog gry (z `goggame-*.info`)
    bool admin = true;           // exec: `runAsAdmin`
    friend bool operator==(const AdminOp&, const AdminOp&) = default;
};

// Kroki skryptu `.cmd`; `reg` albo `op`.
struct CmdStep {
    std::optional<RegValue> reg;
    std::optional<AdminOp> op;
};

// nullopt = polecenie spoza znanych (skrypt uruchamiany bez zmian). `script_dir` = folder skryptu (`%~dp0`).
[[nodiscard]] std::optional<std::vector<CmdStep>> parse_cmd(std::string_view text,
                                                            const std::filesystem::path& script_dir);

[[nodiscard]] std::string admin_op_json(const AdminOp& op);
[[nodiscard]] std::optional<AdminOp> admin_op_from(std::string_view json_text);
// Cofnięcie kroku (reguła zapory, rejestracja filtra); nullopt = krok zostaje (składnik, `exec`, …).
[[nodiscard]] std::optional<AdminOp> undo_of(const AdminOp& op);
// Sprawdzenie jak `gogadmin._check_op`: pliki bezwzględne z dozwolonym rozszerzeniem i istniejące, `exec`
// tylko z katalogu gry (bez dowiązań w ścieżce), nazwy reguł i argumenty skryptów bez znaków `cmd.exe`. Pusty
// tekst = poprawny.
[[nodiscard]] std::string check_admin_op(const AdminOp& op);
// Kod wyjścia programu systemowego oznacza powodzenie (`exec`: każdy — jak GOG Galaxy).
[[nodiscard]] bool admin_exit_ok(const AdminOp& op, std::uint32_t code);

// Uruchomienie z katalogiem roboczym (Windows): z UAC albo bez.
using RunIn = std::function<ElevatedRun(const std::filesystem::path& exe, const std::wstring& arguments,
                                        const std::filesystem::path& cwd)>;
// Wykonanie kroku: `check_admin_op`, potem program systemowy z `System32` (pełna ścieżka) albo program gry.
[[nodiscard]] ClientResult<ElevatedRun> run_admin_op(const AdminOp& op, const RunIn& run);
// Windows: `ShellExecuteEx` „runas” z katalogiem roboczym (w `es-elevate` bez okna UAC) i zwykły proces
// bez okna; oba czekają na koniec.
[[nodiscard]] ElevatedRun run_elevated_in(const std::filesystem::path& exe, const std::wstring& arguments,
                                          const std::filesystem::path& cwd);
[[nodiscard]] ElevatedRun run_hidden(const std::filesystem::path& exe, const std::wstring& arguments,
                                     const std::filesystem::path& cwd);

}  // namespace es::cli::app
