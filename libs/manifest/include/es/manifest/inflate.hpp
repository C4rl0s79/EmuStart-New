#pragma once

// Inflate z limitem (es-manifest-v1 §8, THREAT-MODEL 3.4, R3-04). Tylko strumień zlib (nagłówek RFC 1950),
// bez słownika predefiniowanego. Wynik nigdy nie rośnie ponad podany limit.

#include "es/manifest/canonical.hpp"
#include "es/manifest/errors.hpp"
#include "es/manifest/manifest.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace es::manifest {

// Chunk: wynik musi mieć dokładnie `size` bajtów. Więcej → `decompression_limit`; mniej, ucięty strumień albo
// dane za końcem strumienia → `size_mismatch`; słownik → `unsupported_format`; uszkodzone dane →
// `hash_mismatch`. `size` ponad `limit` → `limit_exceeded` (serwer: części kontenera SFC GOG do 256 MiB).
[[nodiscard]] MResult<std::vector<std::uint8_t>> inflate_chunk(std::span<const std::uint8_t> compressed,
                                                               std::uint64_t size,
                                                               std::uint64_t limit = kMaxChunkSize);

// Dokument (manifest, indeks) o nieznanym rozmiarze: więcej niż `limit` → `decompression_limit`.
[[nodiscard]] MResult<std::vector<std::uint8_t>> inflate_document(std::span<const std::uint8_t> compressed,
                                                                  std::size_t limit = kMaxDocumentBytes);

// Chunk w postaci przechowywanej (`csize` bajtów, `comp`) → dane po dekompresji z kontrolą rozmiarów i
// SHA-256.
[[nodiscard]] MResult<std::vector<std::uint8_t>> verify_chunk(const Chunk& chunk,
                                                              std::span<const std::uint8_t> stored,
                                                              std::uint64_t limit = kMaxChunkSize);

// Kawałek treści skompresowany zlib (poziom 6, jak GogGui); puste = błąd zlib.
[[nodiscard]] std::vector<std::uint8_t> deflate_chunk(std::span<const std::uint8_t> data);

}  // namespace es::manifest
