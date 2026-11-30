#pragma once

// Silnik migracji bazy serwera (docs/db/server-schema.md): tylko do przodu, wersja w `PRAGMA user_version`.
//
// Reguły:
//  - lista migracji to ciąg wersji 1, 2, ..., N bez dziur (inaczej `bad_migrations`);
//  - każda migracja wykonuje się w jednej transakcji razem z podniesieniem `user_version`; błąd = ROLLBACK
//    i baza zostaje na poprzedniej wersji (`migration_failed`);
//  - baza z `user_version` większym niż N (nowsza niż kod) → `schema_too_new`, bez żadnej zmiany w pliku
//    (`open_and_migrate` sprawdza wersję na połączeniu tylko do odczytu, zanim cokolwiek zapisze);
//  - plik, który nie jest bazą serwera (inny `application_id`, ujemna wersja, tabele bez wersji) →
//    `foreign_database`, bez żadnej zmiany w pliku;
//  - wersja jest czytana ponownie wewnątrz transakcji każdej migracji;
//  - brak migracji wstecz.

#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace es::srv::infra {

// `PRAGMA application_id` bazy serwera: „ESN1” (0x45534E31). Ustawiany w migracji 1; plik z inną wartością
// (albo bez wersji, ale z tabelami) nie jest migrowany (`foreign_database`).
inline constexpr std::int64_t kApplicationId = 0x45534E31;

struct Migration {
    int version = 0;
    std::string_view name;
    // Skrypt DDL/DML wielu instrukcji; budowany z literałów i enumów, bez danych z zewnątrz.
    std::string (*script)() = nullptr;
};

// Migracje schematu serwera (0001 = pełny schemat z docs/db/server-schema.md).
[[nodiscard]] std::span<const Migration> server_migrations() noexcept;

// Skrypt migracji 0001 (eksportowany dla testów).
[[nodiscard]] std::string schema_0001_script();

// Najwyższa wersja z listy (0 dla pustej).
[[nodiscard]] int latest_version(std::span<const Migration> migrations) noexcept;

// Stosuje brakujące migracje do `db` (która ma już włączone `foreign_keys`). Zwraca wersję po migracji.
[[nodiscard]] DbResult<int> migrate(Database& db, std::span<const Migration> migrations);

// Otwiera plik bazy serwera: sprawdza wersję (tylko odczyt), ustawia `journal_mode=WAL`,
// `synchronous=NORMAL`, `foreign_keys=ON`, migruje. Wynik: gotowe połączenie.
[[nodiscard]] DbResult<Database> open_and_migrate(
    const std::filesystem::path& file, std::span<const Migration> migrations = server_migrations());

// Wersja zapisana w istniejącym pliku (połączenie tylko do odczytu); nullopt gdy pliku nie ma.
[[nodiscard]] DbResult<std::optional<std::int64_t>> read_file_version(const std::filesystem::path& file);

}  // namespace es::srv::infra
