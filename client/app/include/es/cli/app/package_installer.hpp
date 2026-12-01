#pragma once

// Instalacja pakietu w kliencie (ARCHITECTURE §6.1 kroki 2–4, 7–8): indeks → wybór jednostek → manifesty
// sprawdzone hashem → manifest instalacji M → diff(∅, M) → chunki z serwera do `<plik>.es-part` → SHA-256
// pliku → zmiana nazwy. Stan „zainstalowane” tylko w bazie klienta. Weryfikacja i deinstalacja według
// zapisanego M.

#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/cli/infra/package_store.hpp"
#include "es/manifest/plan.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace es::cli::app {

struct InstallOptions {
    // Sprawdzane przed każdym chunkiem. `pause` zostawia stan do wznowienia, `cancel` usuwa pliki z planu i
    // wpis.
    std::function<bool()> pause;
    std::function<bool()> cancel;
    std::function<void(std::uint64_t done, std::uint64_t total)> progress;
};

class PackageInstaller {
public:
    PackageInstaller(Session& session, db::Database& database, infra::ClientRoot root) noexcept
        : session_(&session), store_(database), root_(std::move(root)) {}

    // `rel_dir` względem <root> (np. `games/<install_dir>`), bez `..` i bez ścieżki bezwzględnej.
    [[nodiscard]] ClientResult<void> install(const std::string& package_id, const std::string& rel_dir,
                                             const manifest::Selection& selection,
                                             const InstallOptions& options = {});
    // Pliki zainstalowanego pakietu, których treść nie zgadza się z manifestem (bez plików `keep`).
    [[nodiscard]] ClientResult<std::vector<std::string>> verify(const std::string& package_id);
    // Usuwa pliki manifestu (bez `keep`) i puste katalogi, potem wpis w bazie.
    [[nodiscard]] ClientResult<void> uninstall(const std::string& package_id);

private:
    Session* session_;
    infra::PackageStore store_;
    infra::ClientRoot root_;
};

}  // namespace es::cli::app
