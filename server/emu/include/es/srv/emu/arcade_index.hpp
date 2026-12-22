#pragma once
// Indeks gier z automatów (6b-10c, port EmustartNXT `arcade.py`): pełna nazwa zestawu, jego rodzic, zestaw, z
// którego dziedziczy pliki, oraz BIOS-y i urządzenia. Źródła: lista FinalBurn Neo i oficjalna lista MAME.

#include "es/db/sqlite.hpp"
#include "es/srv/emu/archive_extractor.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

struct ArcadeSet {
    std::string title;     // „Street Fighter II: The World Warrior (USA 910206)”
    std::string parent;    // `cloneof`; puste = zestaw główny
    std::string romof;     // zestaw z brakującymi plikami (rodzic albo BIOS)
    bool support = false;  // BIOS albo urządzenie: nie jest grą
    friend bool operator==(const ArcadeSet&, const ArcadeSet&) = default;
};
using ArcadeSets = std::map<std::string, ArcadeSet, std::less<>>;  // nazwa zestawu małymi literami

// Czyta XML (`<machine>` albo `<game>`) strumieniowo: lista MAME ma ponad 300 MB.
[[nodiscard]] std::expected<ArcadeSets, std::string> read_arcade_xml(const std::filesystem::path& file);

[[nodiscard]] std::expected<ArcadeSets, std::string> load_arcade_sets(db::Database& db);
// Zestawy, z których `set` dziedziczy pliki, w kolejności (rodzic, BIOS).
[[nodiscard]] std::vector<std::string> arcade_dependencies(const ArcadeSets& sets, std::string_view set);

// Są gry z automatów, a indeksu brak albo minął jego termin (30 dni).
[[nodiscard]] std::expected<bool, std::string> arcade_index_due(db::Database& db, std::int64_t now_ms);
// Pobiera obie listy i podmienia indeks; MAME ma pierwszeństwo. Gdy jedna zawiedzie, zostaje druga, a
// następna próba jest za dobę. Zwraca opis do logu. Wołać pod `DbLock`; `net` sam zwalnia blokadę na czas
// sieci.
[[nodiscard]] std::expected<std::string, std::string> refresh_arcade_index(db::Database& db,
                                                                           const EmuNet& net,
                                                                           const ArchiveExtractor& extractor,
                                                                           const std::filesystem::path& work,
                                                                           std::int64_t now_ms);

}  // namespace es::srv::emu
