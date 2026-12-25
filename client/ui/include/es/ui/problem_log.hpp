#pragma once

// Szczegóły błędów dla administratora (8-37): gracz widzi krótki tekst, a „Kopiuj szczegóły” dokłada kod
// i komunikat źródłowy bez sekretów i nazwy konta Windows. Tylko w pamięci; bezpieczne z wielu wątków.

#include <QString>

namespace es::ui {

void remember_problem(const QString& text, const QString& details);
[[nodiscard]] QString problem_details(const QString& text);  // pusty = brak szczegółów
[[nodiscard]] QString redacted(QString text);

}  // namespace es::ui
