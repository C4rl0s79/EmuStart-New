// Musi się NIE kompilować (CTest: infra.sql_reject_static_array, WILL_FAIL): niestała tablica znaków może być
// wypełniona w czasie działania, więc nie może stać się zapytaniem `Sql` (R3-17).
#include "es/srv/infra/sqlite.hpp"

es::srv::infra::Sql sql_from_static_array() {
    static char buf[] = "SELECT 1";
    return buf;
}
