#pragma once

// Harmonogram aktualizacji klienta (ARCHITECTURE §6.3 pkt 1–4): interwał `daily`/`weekly` z rozrzutem ±10%,
// sprawdzenie przy starcie, gdy zaległe, i na żądanie. Polityka `auto` nakłada zmiany od razu, `ask` zostawia
// je do decyzji; pakiety środowisk (emulator, rdzeń, BIOS) zawsze `auto`.

#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/package_store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

struct UpdateRun {
    std::vector<std::string> applied;
    std::vector<std::string> pending;  // `ask`: czekają na decyzję użytkownika
    std::vector<std::string> gone;     // pakiet albo wersja wycofane na serwerze
    std::vector<std::string> failed;
    std::vector<std::string>
        errors;                // przyczyny nieudanych (po `common::redact`, ≤ 200 znaków), jak `failed`
    bool interrupted = false;  // ustąpiła innemu zadaniu; reszta przy następnym wywołaniu
};

class UpdateScheduler {
public:
    // `random01` daje liczbę z [0, 1) do rozrzutu terminu (testy podają stałą).
    UpdateScheduler(PackageInstaller& installer, infra::UpdateStore& store,
                    std::function<double()> random01 = {});

    // Sprawdza i nakłada, gdy termin minął (albo `force`); nullopt = jeszcze nie pora. Ustala następny
    // termin; gdy sprawdzenie albo aktualizacja któregoś pakietu się nie uda, następna próba najpóźniej za
    // godzinę.
    [[nodiscard]] ClientResult<std::optional<UpdateRun>> run_if_due(std::int64_t now_ms, bool force = false,
                                                                    const InstallOptions& options = {});
    // Następny termin po `now_ms` według ustawienia `updates.check_interval`.
    [[nodiscard]] ClientResult<std::int64_t> next_after(std::int64_t now_ms);

private:
    PackageInstaller* installer_;
    infra::UpdateStore* store_;
    std::function<double()> random01_;
};

}  // namespace es::cli::app
