// Migracja 0007 (wymaganie użytkownika 2026-12-10: każde zadanie pokazuje co robi, postęp i kiedy skończy):
// faza zadania wieloetapowego obok postępu (`job.progress.phase`, events.md §4.7).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0007_script() {
    return R"sql(
ALTER TABLE jobs ADD COLUMN progress_phase TEXT CHECK(progress_phase IS NULL OR length(progress_phase) <= 32);
)sql";
}

}  // namespace es::srv::infra
