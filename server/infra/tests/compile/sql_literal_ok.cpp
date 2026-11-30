// Kontrola pozytywna testu kompilacji `Sql`: literał i tablica constexpr kompilują się. Gdyby ten plik nie
// kompilował się z innego powodu (nagłówki, flagi), testy negatywne przechodziłyby fałszywie.
#include "es/srv/infra/sqlite.hpp"

namespace {
constexpr char kConst[] = "SELECT 1";
}

es::srv::infra::Sql sql_ok_literal() {
    return "SELECT 1";
}

es::srv::infra::Sql sql_ok_constexpr_array() {
    return kConst;
}
