#pragma once
// Eksport gier z ROM-ów do folderu w układzie Batocery (8-71): `roms/<system>` i `bios`, do skopiowania na
// jej udział. Gry zainstalowane są dowiązywane, brakujące pobierane prosto do eksportu, bez instalacji.

#include "es/cli/app/package_installer.hpp"
#include "es/cli/app/runtime_provisioner.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

struct BatoceraBios {
    std::string file;              // względem `bios/`
    std::vector<std::string> md5;  // puste = rozpoznawany po nazwie
};
struct BatoceraSystem {
    std::string folder;
    std::set<std::string> exts;  // puste = nieznane, pliki idą bez zmian
    bool m3u = false;
    std::vector<BatoceraBios> bios;
};
// Klucz = system EmuStartu; `pcenginecd` = płyty PC Engine, dla których Batocera ma osobny folder.
using BatoceraSystems = std::map<std::string, BatoceraSystem, std::less<>>;
[[nodiscard]] std::optional<BatoceraSystems> parse_batocera(std::string_view json);

struct ExportGame {
    std::string title;
    std::string system;
    std::string package;  // `rom:<wydanie>` wybrane na koncie albo domyślne
    std::uint64_t size = 0;
};
struct ExportPlan {
    std::vector<ExportGame> games;
    int skipped = 0;  // bez plików ROM (GOG, Steam) albo niedostępne na serwerze
};
[[nodiscard]] ClientResult<ExportPlan> plan_export(Session& session, const std::vector<std::string>& ids,
                                                   const std::function<bool()>& cancel);

struct ExportResult {
    int games = 0;
    int failed = 0;
    std::string first_error;
    int unreadable = 0;  // format, którego Batocera nie czyta
    int bios = 0;
};
// Ponowione po przerwaniu pomija gotowe gry i dokańcza zaczęty plik.
[[nodiscard]] ClientResult<ExportResult> run_export(PackageInstaller& installer,
                                                    RuntimeProvisioner& provisioner, db::Database& db,
                                                    const ExportPlan& plan, const BatoceraSystems& systems,
                                                    const std::filesystem::path& dir,
                                                    const std::filesystem::path& extractor,
                                                    const InstallOptions& options);

}  // namespace es::cli::app
