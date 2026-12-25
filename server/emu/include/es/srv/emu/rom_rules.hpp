#pragma once
// Reguły nazw ROM-ów, dopasowania folderów, wielopłytowości, tłumaczeń i tagów wariantów
// (port z EmuStartNXT: systems.py, scanner.py, translations.py, library.py; Etap 6b-3, ADR 0021).

#include "es/api/enums.hpp"
#include "es/srv/emu/catalogs.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::emu {

// Normalizacja nazwy folderu (zdejmowanie `[...]`, ` - NKit…`, `(Retool|1G1R)` i znaków niealfanumerycznych).
[[nodiscard]] std::string fold_folder_name(std::string_view name);

// Dopasowuje nazwę folderu (ES, No-Intro, Redump, 1G1R, WHDLoad, ES-DE) do `system_id` w katalogu.
[[nodiscard]] std::optional<std::string> match_folder(const SystemsCatalog& systems,
                                                      std::string_view folder_name);

// Nazwa paczki Amiga WHDLoad → (tytuł, oznaczenia), np. `1869_v1.0_De_AGA_1653` → (`1869`, `(v1.0) (De)
// (AGA)`).
[[nodiscard]] std::pair<std::string, std::string> whd_title(std::string_view stem, bool demo = false);

struct DiscMatch {
    std::string prefix;  // tytuł przed `(Disc N)`
    int index = 0;       // 1..N (także A→1, B→2)
    std::string tail;    // dopisek po płycie
};

[[nodiscard]] std::optional<DiscMatch> disc_of(std::string_view stem);
[[nodiscard]] bool mergeable_disc(std::string_view system_id, std::string_view stem);
[[nodiscard]] std::vector<std::string> playlist_entries(const std::vector<std::string>& rels);

struct ScanUnit {
    std::string entry_rel;
    std::vector<std::string> files;
};

struct MergedRom {
    std::string rel;
    std::vector<std::string> files;
    bool multidisc = false;
    std::string set_name;
};

[[nodiscard]] std::vector<MergedRom> merge_discs(const std::vector<ScanUnit>& units,
                                                 std::string_view system_id = {});

// Tłumaczenia i warianty (translations.py + library.py HIDE_GROUPS).
[[nodiscard]] std::string base_title(std::string_view name);
[[nodiscard]] std::string translation_lang(std::string_view name);
[[nodiscard]] bool is_translation(std::string_view name);
[[nodiscard]] bool is_translation_pool(std::string_view folder_name);
[[nodiscard]] std::string strip_pool_tag(std::string_view folder_name);

// „Final Fantasy VII (USA) (Disc 1)” → („Final Fantasy VII”, „(USA) (Disc 1)”) (scanner.py split_title).
[[nodiscard]] std::pair<std::string, std::string> split_title(std::string_view name);

// System i dopisek folderu z kolekcji tłumaczeń: „Nintendo - Super Famicom [T-En] Collection” → („snes”, „”),
// „Nintendo - Super Famicom - Speed Hacks” → („snes”, „Speed Hacks”) (translations.py split_system).
[[nodiscard]] std::pair<std::optional<std::string>, std::string> split_system(const SystemsCatalog& systems,
                                                                              std::string_view folder_name);

// Język wersji z folderu kolekcji (`[T-En]` → `en`), „+dopisek” dla wersji innych niż tłumaczenie albo język
// folderu nadrzędnego, `?` gdy nieznany (translations.py pool_trans).
[[nodiscard]] std::string pool_trans(const SystemsCatalog& systems, std::string_view folder_name,
                                     std::string_view parent_name);

struct NameLocales {
    std::vector<std::string> regions;    // nazwy No-Intro, np. „USA”, „Europe”
    std::vector<std::string> languages;  // kody, np. „en”, „pt-BR”
};
// Regiony i języki z nawiasów nazwy: `(USA, Europe)`, `(En,Fr,De)`; nawias z czymkolwiek innym pomijany
// (EmustartNXT catalog.regions).
[[nodiscard]] NameLocales name_locales(std::string_view name);

// Rodzaj pliku ze sklepu Xbox 360 w folderze z numerem gry: `<numer gry>/<rodzaj>/<plik>`, oba po 8 cyfr
// szesnastkowych. `nullopt`: inny plik. Kolejność = pierwszeństwo przy starcie gry.
enum class X360File : std::uint8_t { arcade, disc, installed, demo, other, addon };
[[nodiscard]] std::optional<X360File> x360_file(std::string_view path);

// Klucz gry z ROM-u bez `emu:` (`game_ext_ids`): `<system>:<16 znaków szesnastkowych SHA-256 nazwy bazowej>`.
[[nodiscard]] std::string rom_game_ext_id(std::string_view system_id, std::string_view base);

// Maska bitowa `es::api::RomVariantTag` wykryta z nawiasów `(...)` i `[...]` w nazwie ROM-u.
// Podnieś przy każdej zmianie rozpoznawania folderów, nazw albo oznaczeń: serwer skanuje wtedy foldery od
// nowa.
inline constexpr int kRomRulesRev = 5;

// Tańsze wznowienie („Budget”, „Greatest Hits”, „PlayStation the Best”): ta sama gra, ale nie pierwotne
// wydanie.
[[nodiscard]] bool is_reissue(std::string_view name);
[[nodiscard]] std::uint32_t detect_variant_tags(std::string_view name);

// Plik BIOS-u konsoli oznaczony w nazwie („[BIOS] …”): nie jest grą i nie trafia do biblioteki.
[[nodiscard]] bool is_bios_name(std::string_view name);

}  // namespace es::srv::emu
