#pragma once

// Silnik migracji SQLite wspólny dla serwera i klienta: tylko do przodu, wersja w `PRAGMA user_version`,
// znak rozpoznawczy pliku w `PRAGMA application_id` (inny dla serwera i klienta).
//
// Reguły:
//  - lista migracji to ciąg wersji 1, 2, ..., N bez dziur (inaczej `bad_migrations`);
//  - każda migracja wykonuje się w jednej transakcji razem z podniesieniem `user_version`; błąd = ROLLBACK
//    i baza zostaje na poprzedniej wersji (`migration_failed`);
//  - baza z `user_version` większym niż N (nowsza niż kod) → `schema_too_new`, bez żadnej zmiany w pliku
//    (`open_and_migrate` sprawdza wersję na połączeniu tylko do odczytu, zanim cokolwiek zapisze);
//  - plik, który nie jest bazą tego programu (inny `application_id`, ujemna wersja, tabele bez wersji) →
//    `foreign_database`, bez żadnej zmiany w pliku;
//  - wersja jest czytana ponownie wewnątrz transakcji każdej migracji;
//  - brak migracji wstecz.

#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace es::db {

struct Migration {
    int version = 0;
    std::string_view name;
    // Skrypt DDL/DML wielu instrukcji; budowany z literałów i enumów, bez danych z zewnątrz.
    std::string (*script)() = nullptr;
};

// Najwyższa wersja z listy (0 dla pustej).
[[nodiscard]] int latest_version(std::span<const Migration> migrations) noexcept;

// Stosuje brakujące migracje do `db` (która ma już włączone `foreign_keys`). Zwraca wersję po migracji.
[[nodiscard]] DbResult<int> migrate(Database& db, std::span<const Migration> migrations,
                                    std::int64_t application_id);

// Otwiera plik bazy: sprawdza wersję (tylko odczyt), ustawia `journal_mode=WAL`, `cache_size` 64 MiB,
// `synchronous=NORMAL`, `foreign_keys=ON`, migruje. Wynik: gotowe połączenie.
[[nodiscard]] DbResult<Database> open_and_migrate(const std::filesystem::path& file,
                                                  std::span<const Migration> migrations,
                                                  std::int64_t application_id);

// Wersja zapisana w istniejącym pliku (połączenie tylko do odczytu); nullopt gdy pliku nie ma.
[[nodiscard]] DbResult<std::optional<std::int64_t>> read_file_version(const std::filesystem::path& file,
                                                                      std::int64_t application_id);

}  // namespace es::db
