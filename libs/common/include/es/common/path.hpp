#pragma once

#include "es/common/result.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace es::common {

inline constexpr std::size_t kMaxRelPathBytes = 1024;     // UTF-8, całość ścieżki
inline constexpr std::size_t kMaxPathSegmentUnits = 255;  // jednostki UTF-16 na segment (limit NTFS)

// Waliduje ścieżkę względną z danych niezaufanych (manifest, archiwum, żądanie) i zwraca ją w postaci
// kanonicznej: UTF-8, separator `/`. `\` jest traktowany jak `/` (przed sprawdzeniem), więc `a\..\b` jest
// odrzucane tak samo jak `a/../b`.
//
// Odrzucane (kod `invalid_path`): pusta ścieżka; wiodący, końcowy i podwójny separator (ścieżki bezwzględne,
// `\\?\C:\x`, UNC); segmenty `.` i `..`; litera dysku i strumienie NTFS (`:`); znaki `<>"|?*`; znaki
// sterujące U+0000-U+001F i U+007F; niepoprawne UTF-8; segment dłuższy niż 255 jednostek UTF-16; ścieżka
// dłuższa niż 1024 bajtów; segment kończący się kropką lub spacją; zarezerwowane nazwy urządzeń Windows (CON,
// PRN, AUX, NUL, COM0-9, LPT0-9 także z indeksem górnym ¹²³, CONIN$, CONOUT$, CLOCK$) z dowolnym
// rozszerzeniem i spacjami przed kropką.
//
// Nie rozwiązuje dowiązań ani punktów reparse: to robi kod wykonujący zapis (kontrola uchwytem).
[[nodiscard]] Result<std::string> safe_rel(std::string_view rel_utf8);

// Ścieżka ↔ tekst UTF-8 niezależnie od strony kodowej systemu — jedyna droga tej konwersji w projekcie.
// `path::string()` i `path(std::string)` na Windows używają strony kodowej ANSI: polskie znaki wychodzą
// zniekształcone, znaki spoza tej strony rzucają wyjątek (lint `tools/check_path_utf8.py`).
[[nodiscard]] std::string utf8_of(const std::filesystem::path& p);
[[nodiscard]] std::filesystem::path path_of(std::string_view utf8);

// `root / safe_rel(rel)`. `root` nie może być pusty. Wynik leży leksykalnie wewnątrz `root` — bez sprawdzania
// junction i dowiązań (SEC-001); przed operacją na pliku potrzebne osobne sprawdzenie (jak `no_reparse`).
[[nodiscard]] Result<std::filesystem::path> safe_join(const std::filesystem::path& root,
                                                      std::string_view rel_utf8);

}  // namespace es::common
