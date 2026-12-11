# es_db: opakowanie SQLite i silnik migracji wspólne dla serwera i klienta (R3-17: zapytania tylko z `Sql`).
es_add_library(es_db
  ALIAS es::db
  SOURCES
    src/migrations.cpp
    src/sqlite.cpp
  PRIVATE_LINK
    es::common
    unofficial::sqlite3::sqlite3)
