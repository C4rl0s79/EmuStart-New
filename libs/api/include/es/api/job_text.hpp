#pragma once
// Opisy zadań serwera po polsku: rodzaj i faza (events.md §4.7) — jedno źródło dla panelu i okna serwera
// (5d-4).

#include "es/api/enums.hpp"

#include <string_view>

namespace es::api {

[[nodiscard]] std::string_view job_kind_text(ServerJobKind kind) noexcept;
// Nieznana faza: zwraca ją bez zmian.
[[nodiscard]] std::string_view job_phase_text(std::string_view phase) noexcept;

}  // namespace es::api
