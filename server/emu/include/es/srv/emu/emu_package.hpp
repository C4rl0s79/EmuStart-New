#pragma once
// Pakiety emulatorów i rdzeni (6b-8c, port EmustartNXT `emustore._build`): pobrana paczka wydania →
// `es-extract` → chunki, manifest i indeks w magazynie treści → wersja `current` pakietu
// `emu:<id>:<kanał>` albo `core:<nazwa>:<kanał>`.

#include "es/api/enums.hpp"
#include "es/archive/archive_extractor.hpp"
#include "es/db/sqlite.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/release_source.hpp"
#include "es/srv/infra/content_store.hpp"

#include <boost/json/object.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

struct Package {
    api::PackageKind kind = api::PackageKind::emulator;
    std::string id;
    std::string title;
    std::string install_dir;
    std::string label;  // puste = początek skrótu manifestu
    api::ReleaseSourceType source_type = api::ReleaseSourceType::github_release;
    boost::json::object source_fields;
    std::vector<std::string> requires_;
    bool root_files = false;     // pliki zostają w korzeniu ROM-ów (pakiet `rom:`)
    bool keep_previous = false;  // poprzednia wersja zostaje do następnej aktualizacji (cofanie, 8-45)
};

// Pliki już w magazynie → manifest, indeks i wersja `current`. Ta sama treść drugi raz niczego nie zmienia.
[[nodiscard]] std::expected<domain::Id, std::string> publish(infra::ContentStore& store, Package p,
                                                             std::vector<manifest::File> files,
                                                             std::int64_t now_ms);

// Czy plik pakietu należy do użytkownika (konfiguracja, zapisy): wzorce `keep` emulatora i wspólne z NXT.
// `*` obejmuje też `/`, wielkość liter bez znaczenia (jak `fnmatch` w NXT).
[[nodiscard]] bool keep_file(const EmulatorDef& emulator, std::string_view rel);

// Pakuje pobraną wersję pozycji: emulator — najnowsze zatwierdzone wydanie bez pakietu, rdzeń — pobrana
// paczka. Wynik do logu („spakowany …”, „bez zmian”). Błąd nie rusza wersji `current`. `dir` = katalog
// pobranych paczek (`check_item`), `work` = katalog roboczy (czyszczony). Wołać pod `DbLock`: praca na
// plikach zwalnia blokadę.
[[nodiscard]] std::expected<std::string, std::string> package_item(
    db::Database& db, infra::ContentStore& store, const archive::ArchiveExtractor& extractor,
    const EmulatorCatalog& catalog, const std::filesystem::path& dir, const std::filesystem::path& work,
    const NeededItem& item, std::int64_t now_ms);

// Pliki BIOS z folderu serwera → pakiet `bios:all` (układ folderu `system` RetroArcha). Zwraca opis wyniku.
[[nodiscard]] std::expected<std::string, std::string> package_bios(db::Database& db,
                                                                   infra::ContentStore& store,
                                                                   const EmulatorCatalog& catalog,
                                                                   std::int64_t now_ms);

}  // namespace es::srv::emu
