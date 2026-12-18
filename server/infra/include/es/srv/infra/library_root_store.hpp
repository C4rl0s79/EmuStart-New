#pragma once

// Korzenie biblioteki (`library_roots`, ADR 0016): lista z liczbą plików, dodanie, usunięcie. Sprawdzenie
// katalogu na dysku (`check_root_dir`) przez Win32: lokalny dysk stały, istniejący katalog, postać
// kanoniczna.

#include "es/api/dto.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::infra {

enum class RootRemoval { removed, not_found, in_use };

class LibraryRootStore {
public:
    explicit LibraryRootStore(Database& db) noexcept : db_(&db) {}

    [[nodiscard]] DbResult<std::vector<api::LibraryRoot>> list();
    // Podsumowanie systemów ROM (6b-8a): grupowanie `root_file_paths` + `file_objects` po pierwszym segmencie
    // ścieżki (podkatalog systemu) dla korzeni `kind = 'roms'`, z dopasowaniem do `systems` i `rom_variants`.
    [[nodiscard]] DbResult<std::vector<api::RomSystemSummary>> rom_systems();
    // `path` już kanoniczna. Drugi korzeń `gog` albo ta sama ścieżka → `constraint`.
    [[nodiscard]] DbResult<std::int64_t> insert(const api::LibraryRootCreate& req, std::string_view path,
                                                std::int64_t now);
    // `in_use`: korzeń ma pliki w `root_file_paths`, przejęcie GOG albo jest przejętym magazynem GOG.
    [[nodiscard]] DbResult<RootRemoval> remove(std::int64_t id);

private:
    Database* db_;
};

enum class RootDirErrc { not_absolute, not_local, not_directory, system_dir };

// Katalog istniejący na dysku stałym tego komputera (dysk sieciowy, UNC, wymienny → `not_local`), poza
// katalogiem Windows; wynik bez prefiksu `\\?\`, z wielkością liter z dysku.
[[nodiscard]] std::expected<std::filesystem::path, RootDirErrc> check_root_dir(
    const std::filesystem::path& p);

// `inner` równy albo wewnątrz `outer` (porównanie bez wielkości liter, po segmentach).
[[nodiscard]] bool path_within(const std::filesystem::path& inner, const std::filesystem::path& outer);

}  // namespace es::srv::infra
