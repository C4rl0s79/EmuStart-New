#pragma once

// Opakowanie SQLite serwera: wspólna biblioteka `es_db` (libs/db) pod dotychczasowymi nazwami es::srv::infra.
// Zasady (R3-17, zapytania tylko z `Sql`) opisuje es/db/sqlite.hpp.

#include "es/db/sqlite.hpp"

namespace es::srv::infra {

using db::Database;
using db::DbErrc;
using db::DbError;
using db::Sql;
using db::Statement;
using db::to_string;
using db::Transaction;

template <class T>
using DbResult = db::DbResult<T>;

}  // namespace es::srv::infra
