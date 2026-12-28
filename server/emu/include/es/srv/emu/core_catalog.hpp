#pragma once

#include "es/archive/archive_extractor.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <map>
#include <set>

namespace es::srv::emu {

struct CoreSnapshot {
    std::map<std::string, std::string> info;
    std::set<std::string> binaries;
};

[[nodiscard]] std::expected<std::string, std::string> publish_core_snapshot(db::Database& db,
                                                                            const SystemsCatalog& systems,
                                                                            const EmulatorCatalog& bootstrap,
                                                                            const CoreSnapshot& snapshot);

[[nodiscard]] std::expected<std::string, std::string> refresh_core_catalog(
    db::Database& db, const SystemsCatalog& systems, const EmulatorCatalog& bootstrap, const EmuNet& net,
    const archive::ArchiveExtractor& extractor, const std::filesystem::path& work);

}  // namespace es::srv::emu
