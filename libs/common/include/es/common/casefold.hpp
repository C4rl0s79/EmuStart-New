#pragma once

#include "es/common/result.hpp"

#include <span>
#include <string>
#include <string_view>

namespace es::common {

// Pełny case folding Unicode (statusy C+F z CaseFolding.txt, bez wariantu tureckiego T) z tabeli wbudowanej w
// kod: wynik jest taki sam na Windows i Linuksie i nie zależy od ustawień regionalnych. Np. U+00DF (ß) i
// U+1E9E dają "ss", a U+0130 (İ) daje "i" + U+0307.
[[nodiscard]] std::u32string fold(std::u32string_view cps);

// Wyjątek ręczny: U+0131 (ı) składa się do "i", jak w tablicy $UpCase NTFS (założenie do weryfikacji na
// NTFS).
//
// Normalizacja Unicode (NFC/NFD) NIE jest wykonywana: "é" zapisane jako U+00E9 i jako e + U+0301 to dla
// `fold` różne ścieżki. Windows i Linux ich nie utożsamiają, a macOS (HFS+/APFS normalizuje) nie jest
// celem 1.0. Normalizację NFC wymusza walidacja manifestu (`non_canonical`, Etap 3).
//
// To samo dla UTF-8; błąd `invalid_utf8` dla niepoprawnego wejścia.
[[nodiscard]] Result<std::string> fold_utf8(std::string_view utf8);

// `duplicate_path`, gdy dwie ścieżki z listy są równe po `fold_utf8` (w tym identyczne). Niepoprawne UTF-8
// daje `invalid_utf8`. Służy do wykrywania kolizji ścieżek różniących się tylko wielkością liter
// (THREAT-MODEL R2-02).
[[nodiscard]] Result<void> check_no_case_duplicates(std::span<const std::string> paths);

}  // namespace es::common
