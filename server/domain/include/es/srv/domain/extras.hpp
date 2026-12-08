#pragma once

// Klasyfikacja extras GOG (ADR 0001 „Extras”; koncepcja `_HEAVY_RE` GogGui): serwer bierze tylko dodatki.
// Wykluczane automatycznie: stare i alternatywne wersje gry, łatki językowe, patche i instalatory.
// shortcut: reguły w kodzie zamiast `server/data/extras-rules.json` (ADR 0001); plik reguł, gdy panel (5b)
// albo administrator będzie ich potrzebował bez nowego wydania serwera.

#include "es/api/enums.hpp"

#include <cstdint>
#include <string_view>

namespace es::srv::domain {

// Klasa po nazwie extras, typie z GOG (`manuals`, `audio`, `game add-ons`…) i rozmiarze z API.
[[nodiscard]] api::ExtrasClass classify_extra(std::string_view name, std::string_view type,
                                              std::uint64_t size);
// Nazwa pliku z rozszerzeniem wykonywalnym albo instalatora (`.exe`, `.msi`, `.bin`…): klasa `installer`.
[[nodiscard]] bool executable_file(std::string_view file_name);
// `exclude_auto` dla `game_version`, `language_patch`, `patch`, `installer`; inaczej `include`.
[[nodiscard]] api::ExtrasDecision default_decision(api::ExtrasClass cls) noexcept;
// Decyzja oznacza pobranie (`include` albo `include_admin`).
[[nodiscard]] bool included(api::ExtrasDecision decision) noexcept;

}  // namespace es::srv::domain
