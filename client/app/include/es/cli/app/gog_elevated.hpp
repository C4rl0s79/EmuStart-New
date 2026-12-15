#pragma once

// Sesja podniesienia na czas instalacji gry GOG (5c-23, ADR 0010): jedno okno UAC, `es-elevate.exe` wykonuje
// kroki z allowlisty zlecone przez klienta potokiem nazwanym. Polecenia: `redist`, `reg`, `sdb` i `admin`
// (kroki `Execute`, 5c-35); nic innego.

#include "es/cli/app/enrollment.hpp"
#include "es/cli/app/gog_exec.hpp"
#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/gog_redist.hpp"
#include "es/cli/app/gog_script.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

inline constexpr std::size_t kMaxElevatedMessage = std::size_t{1} << 20U;

// Polecenia klienta (JSON). Ścieżki w UTF-8, dane wartości binarnych szesnastkowo.
// `redist`: sam `id`; instalator wybiera `es-elevate` z `<katalog EmuStart>/redist/<id>/`
// (`redist_installer`).
[[nodiscard]] std::string encode_redist_request(std::string_view id);
[[nodiscard]] std::string encode_reg_request(const std::vector<RegValue>& values, bool remove,
                                             const std::vector<RegValue>& drop_keys);
// `sdb`: plik `.sdb` (ścieżka bezwzględna; przy `remove` nieużywana) i GUID bazy.
// `admin`: krok `Execute` (`AdminOp`); `es-elevate` sprawdza go `check_admin_op`.
[[nodiscard]] std::string encode_admin_request(const AdminOp& op);
[[nodiscard]] std::string encode_sdb_request(const std::filesystem::path& file, std::string_view guid,
                                             bool remove);

// Strona `es-elevate`: wykonawcy kroków (prawdziwe albo atrapy w testach).
struct ElevatedHandlers {
    std::filesystem::path redist_root;  // `<katalog EmuStart>/redist`
    RunRedist redist;                   // dostaje argumenty z tablicy `redist_arguments`, nie z polecenia
    std::function<ClientResult<ElevatedRun>(const std::vector<RegValue>& values, bool remove,
                                            const std::vector<RegValue>& drop_keys)>
        reg;
    std::function<ClientResult<ElevatedRun>(const std::filesystem::path& file, const std::string& guid,
                                            bool remove)>
        sdb;
    std::function<ClientResult<ElevatedRun>(const AdminOp& op)> admin;
};

// Sprawdza polecenie (operacja, `id` z tablicy redist, każda wartość i klucz przez `check_reg_value`/
// `allowed_subkey`, tylko HKLM; `sdb`: GUID przez `sdb_guid`, plik bezwzględny `.sdb`) i wykonuje je;
// odpowiedź JSON. Niepoprawne polecenie = `{"ok":false,…}`.
[[nodiscard]] std::string handle_elevated_request(std::string_view request, const ElevatedHandlers& handlers);

// Strona klienta: odpowiedź → wynik. Odpowiedź spoza kontraktu = błąd (`failed` / `protocol`).
[[nodiscard]] RedistOutcome decode_redist_reply(std::string_view reply);
// Odpowiedź na `reg` i `sdb`.
[[nodiscard]] ClientResult<ElevatedRun> decode_reg_reply(std::string_view reply);

// Sesja po stronie klienta (Windows): potok o losowej nazwie, `es-elevate.exe` uruchomiony z UAC.
class ElevatedSession {
public:
    enum class State { active, declined, failed };

    // Pokazuje okno UAC. Odmowa = `declined` (bez kolejnych okien w tej instalacji).
    [[nodiscard]] static std::unique_ptr<ElevatedSession> open(const std::filesystem::path& helper);
    ~ElevatedSession();
    ElevatedSession(const ElevatedSession&) = delete;
    ElevatedSession& operator=(const ElevatedSession&) = delete;
    ElevatedSession(ElevatedSession&&) = delete;
    ElevatedSession& operator=(ElevatedSession&&) = delete;

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const std::string& failure() const noexcept { return failure_; }
    [[nodiscard]] RedistOutcome run_redist(std::string_view id);
    [[nodiscard]] ClientResult<ElevatedRun> import_reg(const std::vector<RegValue>& values, bool remove,
                                                       const std::vector<RegValue>& drop_keys);
    [[nodiscard]] ClientResult<ElevatedRun> run_admin(const AdminOp& op);
    [[nodiscard]] ClientResult<ElevatedRun> run_sdb(const std::filesystem::path& file,
                                                    const std::string& guid, bool remove);

private:
    ElevatedSession() = default;
    [[nodiscard]] std::optional<std::string> call(const std::string& request);

    State state_ = State::failed;
    std::string failure_;
    void* pipe_ = nullptr;     // HANDLE
    void* process_ = nullptr;  // HANDLE `es-elevate`
};

// `es-elevate.exe --pipe <nazwa> --parent <pid>`: łączy się z potokiem, sprawdza proces-rodzica i obsługuje
// polecenia do zamknięcia potoku. Kod wyjścia 0 = zakończona normalnie.
[[nodiscard]] int elevated_main(int argc, wchar_t** argv);

// Nazwa potoku sesji: 32 znaki szesnastkowe (klient tworzy, `es-elevate` sprawdza tą samą regułą).
[[nodiscard]] std::optional<std::string> new_pipe_token();
[[nodiscard]] bool valid_pipe_token(std::wstring_view token);

}  // namespace es::cli::app
