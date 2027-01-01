#pragma once

// Migracje bazy serwera (docs/db/server-schema.md) na wspólnym silniku `es_db` (libs/db/migrations.hpp: tylko
// do przodu, wersja w `user_version`, obcy plik nietknięty). Tu: lista migracji serwera i jego
// `application_id`.

#include "es/db/migrations.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace es::srv::infra {

// `PRAGMA application_id` bazy serwera: „ESN1” (0x45534E31). Plik z inną wartością (albo bez wersji, ale z
// tabelami) nie jest migrowany (`foreign_database`).
inline constexpr std::int64_t kApplicationId = 0x45534E31;

using db::latest_version;
using db::Migration;

// Migracje schematu serwera (0001 = pełny schemat z docs/db/server-schema.md, 0002 = indeks
// `chunk_md5c(sha256)`).
[[nodiscard]] std::span<const Migration> server_migrations() noexcept;

// Skrypt migracji 0001 (eksportowany dla testów).
[[nodiscard]] std::string schema_0001_script();
[[nodiscard]] std::string schema_0002_script();
[[nodiscard]] std::string schema_0003_script();
[[nodiscard]] std::string schema_0004_script();
[[nodiscard]] std::string schema_0005_script();
[[nodiscard]] std::string schema_0006_script();
[[nodiscard]] std::string schema_0007_script();
[[nodiscard]] std::string schema_0008_script();
[[nodiscard]] std::string schema_0009_script();
[[nodiscard]] std::string schema_0010_script();

[[nodiscard]] std::string schema_0011_script();
[[nodiscard]] std::string schema_0012_script();
[[nodiscard]] std::string schema_0013_script();
[[nodiscard]] std::string schema_0014_script();
[[nodiscard]] std::string schema_0015_script();
[[nodiscard]] std::string schema_0016_script();
[[nodiscard]] std::string schema_0017_script();
[[nodiscard]] std::string schema_0018_script();
[[nodiscard]] std::string schema_0019_script();
[[nodiscard]] std::string schema_0020_script();
[[nodiscard]] std::string schema_0021_script();
[[nodiscard]] std::string schema_0022_script();
[[nodiscard]] std::string schema_0023_script();
[[nodiscard]] std::string schema_0024_script();
[[nodiscard]] std::string schema_0025_script();
[[nodiscard]] std::string schema_0026_script();
[[nodiscard]] std::string schema_0027_script();
[[nodiscard]] std::string schema_0028_script();
[[nodiscard]] std::string schema_0029_script();
[[nodiscard]] std::string schema_0030_script();
[[nodiscard]] std::string schema_0031_script();
[[nodiscard]] std::string schema_0032_script();
[[nodiscard]] std::string schema_0033_script();
[[nodiscard]] std::string schema_0034_script();
[[nodiscard]] std::string schema_0035_script();
[[nodiscard]] std::string schema_0036_script();
[[nodiscard]] std::string schema_0037_script();
[[nodiscard]] std::string schema_0038_script();
[[nodiscard]] std::string schema_0039_script();
[[nodiscard]] std::string schema_0040_script();
[[nodiscard]] std::string schema_0041_script();
[[nodiscard]] std::string schema_0042_script();
// Podmiana znaczników `@NazwaEnumu@` na listę nazw enumu z drogi (dla skryptów migracji).
[[nodiscard]] std::string expand_schema_enums(std::string_view text);

[[nodiscard]] inline DbResult<int> migrate(Database& database, std::span<const Migration> migrations) {
    return db::migrate(database, migrations, kApplicationId);
}

[[nodiscard]] inline DbResult<Database> open_and_migrate(
    const std::filesystem::path& file, std::span<const Migration> migrations = server_migrations()) {
    return db::open_and_migrate(file, migrations, kApplicationId);
}

[[nodiscard]] inline DbResult<std::optional<std::int64_t>> read_file_version(
    const std::filesystem::path& file) {
    return db::read_file_version(file, kApplicationId);
}

}  // namespace es::srv::infra
