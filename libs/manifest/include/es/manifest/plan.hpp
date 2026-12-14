#pragma once

// Wybór i scalanie jednostek (es-manifest-v1 §6) oraz diff instalacji (§7). Wyniki są deterministyczne:
// nie zależą od kolejności wejścia, ustawień regionalnych ani kolejności plików na dysku (P7).

#include "es/manifest/manifest.hpp"

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace es::manifest {

struct Selection {
    std::vector<std::string> languages;  // wybrane języki (BCP 47, porównanie bez wielkości liter)
    std::string primary_language;        // język główny (wygrywa kolizje z dodatkowymi)
    std::vector<std::string> dlcs;       // wybrane DLC (product_id)
    // Pliki pominięte przez gracza (ścieżki z manifestu, np. extras); reszta, także nowe pliki, wybrana.
    std::vector<std::string> skipped_files;
};

// Produkt bazowy pakietu gry GOG (`gog:<pid>` → `<pid>`); dla innych rodzajów pusty (wszystko jest bazą).
[[nodiscard]] std::string base_product(const EsIndex& index);

// Jednostki do instalacji (§6 „Wybór”), w kolejności `key`.
[[nodiscard]] std::vector<IndexUnit> select_units(const EsIndex& index, const Selection& selection);

// Scala manifesty wybranych jednostek w manifest instalacji (`unit = {files, "install"}`). Kolizja ścieżek:
// wyższy priorytet wygrywa (baza < DLC w kolejności rosnącego product_id; w obrębie gry i każdego DLC: bez
// języka < języki dodatkowe w kolejności `languages` (wcześniejszy wyżej) < język główny); równy priorytet
// i różna treść → `ambiguous_path`.
// Języki gry się wykluczają (5c-16): dwie jednostki z jednym, różnym językiem mają ten sam plik (`fold`)
// z różną treścią — każdy język nadpisuje pozostałe. Pomija `goggame-*.info` (metadane GOG w każdym depocie).
// Wołający podaje jednostki samej gry (bez DLC i zależności).
[[nodiscard]] bool languages_exclusive(const std::vector<std::pair<IndexUnit, EsManifest>>& units);

[[nodiscard]] MResult<EsManifest> merge_units(const EsIndex& index, const Selection& selection,
                                              const std::vector<std::pair<IndexUnit, EsManifest>>& units);

// ---------------------------------------------------------------------------------------------- diff
struct LocalSource {
    std::string path;  // plik lokalny z danym chunkiem
    std::uint64_t offset = 0;
    friend bool operator==(const LocalSource&, const LocalSource&) = default;
};

// sha256 chunka → miejsce lokalne. Uporządkowane, więc wynik nie zależy od kolejności wstawiania.
using LocalIndex = std::map<Digest, LocalSource>;

// Chunki dostępne w plikach manifestu (pierwsze wystąpienie w kolejności plików i offsetów).
[[nodiscard]] LocalIndex local_index_of(const EsManifest& m);

struct ChunkPlan {
    Chunk chunk;                       // chunk pliku docelowego (offset w pliku docelowym)
    std::optional<LocalSource> local;  // nullopt = z serwera
    friend bool operator==(const ChunkPlan&, const ChunkPlan&) = default;
};

struct FilePlan {
    File target;
    std::vector<ChunkPlan> chunks;
    friend bool operator==(const FilePlan&, const FilePlan&) = default;
};

struct RenameCase {
    std::string from;
    std::string to;
    friend bool operator==(const RenameCase&, const RenameCase&) = default;
};

struct Download {
    Digest sha256{};
    std::uint64_t csize = 0;
    friend bool operator==(const Download&, const Download&) = default;
};

struct Plan {
    std::vector<FilePlan> add;            // tylko w nowym
    std::vector<FilePlan> replace;        // w obu, inna treść (sha256, size albo flags)
    std::vector<RenameCase> rename_case;  // ten sam fold, inne bajty ścieżki, ta sama treść
    std::vector<std::string> remove;      // tylko w starym, bez `keep`
    std::vector<Download> download_set;   // unikalne chunki z serwera, posortowane po sha256
    std::uint64_t download_bytes = 0;     // suma csize download_set
    std::uint64_t reuse_bytes = 0;        // suma size chunków z lokalnych plików
    friend bool operator==(const Plan&, const Plan&) = default;
};

// `old` może być pustym manifestem (świeża instalacja). `local` domyślnie: chunki z `old`.
[[nodiscard]] Plan diff(const EsManifest& old_manifest, const EsManifest& new_manifest,
                        const LocalIndex* local = nullptr);

// Kanoniczny zapis planu (P7: identyczne bajty na każdym komputerze).
[[nodiscard]] std::string serialize(const Plan& plan);

}  // namespace es::manifest
