#pragma once
// BIOS-y (6b-9b, port EmustartNXT `bios.py` i `remote._bios_get`): folder na serwerze w układzie `system`
// RetroArcha, lista plików potrzebnych rdzeniom (z `.info` w pakiecie RetroArcha) i pakiet `bios:all`.

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/infra/content_store.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

inline constexpr std::string_view kBiosPackage = "bios:all";
inline constexpr std::uint64_t kBiosMaxFile = std::uint64_t{64} << 20U;  // jak NXT

struct Firmware {
    std::string path;  // względem folderu `system`, z `/`
    bool required = false;
    std::optional<crypto::Md5Digest> md5;  // z `notes`; brak = `.info` nie podaje sumy
};

struct CoreInfoMeta {
    std::string display_version;
    std::vector<Firmware> firmware;
};

// `display_version` i `firmwareN_*` z bezpieczną ścieżką (NXT `_bios_rel`: do 4 segmentów, bez `..`).
[[nodiscard]] CoreInfoMeta parse_core_info(std::string_view info_text);

struct BiosItem {
    Firmware file;
    std::vector<std::string> used_by;   // nazwy rdzeni i emulatorów
    std::optional<std::uint64_t> size;  // brak = pliku nie ma w folderze
    std::optional<bool> md5_ok;         // brak = nie ma pliku albo sumy do porównania
    std::filesystem::path source;       // gdzie plik leży, względem folderu; w pakiecie zawsze `file.path`
};

// Folder BIOS-ów; nullopt = nie wybrano.
[[nodiscard]] std::expected<std::optional<std::filesystem::path>, std::string> bios_folder(db::Database& db);
[[nodiscard]] std::expected<void, std::string> set_bios_folder(db::Database& db,
                                                               const std::optional<std::string>& path);

// Pliki potrzebne rdzeniom i emulatorom biblioteki, posortowane po ścieżce. Pusta lista także wtedy, gdy
// RetroArch nie jest jeszcze spakowany. Odczyt plików poza blokadą bazy.
[[nodiscard]] std::expected<std::vector<BiosItem>, std::string> bios_items(db::Database& db,
                                                                           infra::ContentStore& store,
                                                                           const EmulatorCatalog& catalog);

}  // namespace es::srv::emu
