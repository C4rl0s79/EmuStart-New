#pragma once

// Klasyfikacja extras GOG (ADR 0001 „Extras”; koncepcja `_HEAVY_RE` GogGui): serwer bierze tylko dodatki.
// Wykluczane automatycznie: stare i alternatywne wersje gry, łatki językowe, patche i instalatory.
// shortcut: reguły w kodzie zamiast `server/data/extras-rules.json` (ADR 0001); plik reguł, gdy panel (5b)
// albo administrator będzie ich potrzebował bez nowego wydania serwera.

#include "es/api/enums.hpp"

#include <cstdint>
#include <string_view>

namespace es::srv::domain {

// Klasa po nazwie extras i typie z GOG (`manuals`, `audio`, `game add-ons`…). Bez reguły rozmiaru (5c-12:
// duże paczki grafik, np. HD Art Pack, to dodatki, nie wersje gry).
[[nodiscard]] api::ExtrasClass classify_extra(std::string_view name, std::string_view type);
// 5c-12: `pending` (czeka na decyzję administratora), gdy pozycja wygląda na całą starą wersję gry — nazwa
// (numer wersji, Legacy, Classic, Next-gen, Part N…) albo rozmiar ≥ 25% gry (`game_size` 0 = nieznany);
// inaczej `include` (także instalatory, łatki, paczki językowe). Pomyłka daje „czeka”, nigdy „pominięte”.
[[nodiscard]] api::ExtrasDecision default_decision(std::string_view name, std::uint64_t size,
                                                   std::uint64_t game_size);
// Decyzja oznacza pobranie (`include` albo `include_admin`).
[[nodiscard]] bool included(api::ExtrasDecision decision) noexcept;

}  // namespace es::srv::domain
