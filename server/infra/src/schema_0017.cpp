// Migracja 0017 (5d-5): bez przejmowania archiwum GogGui — tabele dziennika przejęcia, znacznik korzenia
// `adopted_at`, zadania `gog_adopt` i ustawienie `gog.adopt_io_threads` znikają (bez zgodności wstecznej).

#include "es/srv/infra/migrations.hpp"

#include <string>

namespace es::srv::infra {

std::string schema_0017_script() {
    return "DROP TABLE IF EXISTS adopt_records;\n"
           "DROP TABLE IF EXISTS gog_adoption;\n"
           "ALTER TABLE library_roots DROP COLUMN adopted_at;\n"
           "DELETE FROM job_checkpoints WHERE job_id IN (SELECT id FROM jobs WHERE kind = 'gog_adopt');\n"
           "DELETE FROM jobs WHERE kind = 'gog_adopt';\n"
           "DELETE FROM settings WHERE key = 'gog.adopt_io_threads';\n";
}

}  // namespace es::srv::infra
