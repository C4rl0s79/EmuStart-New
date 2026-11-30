#pragma once

// Błędy walidacji manifestów (docs/spec/es-manifest-v1.md §9). Mapowanie na `ErrorCode` API robi warstwa
// wyżej.

#include <expected>
#include <string>
#include <string_view>
#include <utility>

namespace es::manifest {

enum class ManifestErrc {
    unsupported_format,    // inny `format`/`version`, nieznany rodzaj, id pakietu niezgodne z rodzajem
    non_canonical,         // dokument nie jest w postaci kanonicznej (§2) albo ma pola spoza schematu
    invalid_path,          // ścieżka odrzucona przez safe_rel albo niekanoniczna
    duplicate_path,        // dwie ścieżki równe po fold
    path_prefix_conflict,  // plik jest katalogiem innego pliku
    chunk_gap,             // dziura między chunkami pliku
    chunk_overlap,         // chunki pliku nachodzą na siebie
    size_mismatch,         // sumy rozmiarów, `csize` niezgodne z `comp`, rozmiar po dekompresji
    limit_exceeded,        // limity §8 i rozmiaru chunka
    decompression_limit,   // inflate przekroczył dozwolony rozmiar
    ambiguous_path,        // ta sama ścieżka z różną treścią przy równym priorytecie (§6)
    hash_mismatch,         // SHA-256 niezgodne (chunk, plik pusty, manifest względem indeksu)
};

[[nodiscard]] std::string_view to_string(ManifestErrc code) noexcept;

struct ManifestError {
    ManifestErrc code = ManifestErrc::non_canonical;
    std::string detail;  // bez danych wrażliwych; ścieżki z manifestu są jawne
};

template <class T>
using MResult = std::expected<T, ManifestError>;

[[nodiscard]] inline std::unexpected<ManifestError> fail(ManifestErrc code, std::string detail) {
    return std::unexpected<ManifestError>(ManifestError{code, std::move(detail)});
}

}  // namespace es::manifest
