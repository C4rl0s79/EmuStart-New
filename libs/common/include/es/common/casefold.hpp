#pragma once

#include "es/common/result.hpp"

#include <span>
#include <string>
#include <string_view>

namespace es::common {

// Dwa rodzaje składania wielkości liter Unicode (decyzja użytkownika 2026-11-30), oba z tabel wbudowanych w
// kod: wynik jest taki sam na Windows i Linuksie i nie zależy od ustawień regionalnych.
//
// ŚCIEŻKI — `fold_path`: proste składanie (statusy C+S z CaseFolding.txt), jeden punkt kodowy na jeden, jak
// tablica $UpCase NTFS. „ẞ” i „ß” to ten sam plik, ale „ß” i „ss” nie (NTFS to dwa różne pliki). „İ” (U+0130)
// nie ma prostego złożenia i zostaje bez zmian. Wyjątek ręczny: U+0131 (ı) → „i”, bo $UpCase NTFS zapisuje
// jego wielką literę jako „I” (założenie do weryfikacji na prawdziwym woluminie; wolimy fałszywy duplikat niż
// kolizję). Używane w manifestach (es-manifest-v1 §2) i przy wykrywaniu kolizji ścieżek (R2-02).
//
// NAZWY GIER — `fold_name`: pełne składanie (statusy C+F), np. „ß” → „ss”, „İ” → „i” + U+0307. Do
// porównywania tytułów zapisanych na różne sposoby (deduplikacja, łączenie wersji z tłumaczeniem). Nigdy dla
// ścieżek.
//
// Normalizacja Unicode (NFC/NFD) NIE jest wykonywana: „é” jako U+00E9 i jako e + U+0301 to różne napisy. NFC
// ścieżek wymusza walidacja manifestu (`non_canonical`).
[[nodiscard]] std::u32string fold_path(std::u32string_view cps);
[[nodiscard]] std::u32string fold_name(std::u32string_view cps);

// To samo dla UTF-8; błąd `invalid_utf8` dla niepoprawnego wejścia.
[[nodiscard]] Result<std::string> fold_path_utf8(std::string_view utf8);
[[nodiscard]] Result<std::string> fold_name_utf8(std::string_view utf8);

// `duplicate_path`, gdy dwie ścieżki z listy są równe po `fold_path_utf8` (w tym identyczne). Niepoprawne
// UTF-8 daje `invalid_utf8`. Wykrywa kolizje ścieżek różniących się tylko wielkością liter (THREAT-MODEL
// R2-02).
[[nodiscard]] Result<void> check_no_case_duplicates(std::span<const std::string> paths);

}  // namespace es::common
