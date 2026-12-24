#pragma once

// Podmiana programu klienta (8-1, ADR 0015). Klient rozpakowuje sprawdzone wydanie do `<root>/update/new`
// i uruchamia kopię `es-launcher` z `<root>/update/run`. Launcher czeka na jego koniec, odkłada kopie
// zmienianych plików i bazy klienta do `update/old`, podmienia pliki i uruchamia nową wersję. Bez jej
// potwierdzenia przywraca kopie. `update/state` mówi, co zostało do cofnięcia po przerwaniu.

#include "es/cli/infra/package_files.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::infra {

inline constexpr std::wstring_view kPostUpdateArg = L"--post-update";  // start na próbę, blokadę ma launcher

[[nodiscard]] std::filesystem::path update_dir(const std::filesystem::path& root);

// Trwa podmiana: jeden launcher naraz, a klient uruchomiony ręcznie ustępuje.
class UpdateLock {
public:
    [[nodiscard]] static std::optional<UpdateLock> take(const std::filesystem::path& root);
    UpdateLock(UpdateLock&& other) noexcept;
    UpdateLock& operator=(UpdateLock&&) = delete;
    UpdateLock(const UpdateLock&) = delete;
    UpdateLock& operator=(const UpdateLock&) = delete;
    ~UpdateLock();

private:
    explicit UpdateLock(void* handle) noexcept : handle_(handle) {}
    void* handle_;
};

// Klient: `update/new` jest kompletne; uruchamia launchera. Potem klient ma się zamknąć.
[[nodiscard]] FileResult<void> begin_update(const std::filesystem::path& root, std::string_view version,
                                            const std::vector<std::wstring>& client_args);

enum class UpdateOutcome {
    installed,
    restored,   // zostaje poprzednia wersja (w tym: nic nie zmieniono)
    incomplete  // nie udało się przywrócić wszystkich plików; ponowi `recover_update`
};

// Launcher, z blokadą i po zamknięciu klienta. `trial` uruchamia nową wersję; true = potwierdziła start.
// Przy false nie może już działać.
[[nodiscard]] UpdateOutcome apply_update(const std::filesystem::path& root,
                                         const std::function<bool()>& trial);
// Launcher: cofa podmianę przerwaną w połowie.
[[nodiscard]] UpdateOutcome recover_update(const std::filesystem::path& root);

// Klient na początku: false = ma się zamknąć, bo trwa podmiana albo launcher cofa przerwaną.
[[nodiscard]] bool may_start(const std::filesystem::path& root, const std::vector<std::wstring>& args);
// Klient po otwarciu bazy i okna: nowa wersja działa.
void confirm_update(const std::filesystem::path& root);
[[nodiscard]] bool update_confirmed(const std::filesystem::path& root);
// Wersja, której instalacja się nie udała; zwracana raz.
[[nodiscard]] std::optional<std::string> take_failed_update(const std::filesystem::path& root);

}  // namespace es::cli::infra
