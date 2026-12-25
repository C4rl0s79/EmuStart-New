#pragma once
// Serwis runtime, wariantów ROM i preferencji konta (Etap 6b-6, ADR 0018/0021).

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace es::srv::emu {

struct ServiceError {
    api::ErrorCode code = api::ErrorCode::internal;
    std::string detail;
};

using UserEmuPrefs = api::AccountPreferences;

// Wszystkie pakiety `bios_set`, `emulator`, `emu_core` w wersji `current`, w kolejności instalacji (ADR
// 0018): BIOS-y, potem według liczby gier obsługiwanych systemów.
[[nodiscard]] std::expected<api::RuntimeSet, std::string> list_runtime_packages(db::Database& db);

[[nodiscard]] std::expected<UserEmuPrefs, std::string> get_user_emu_prefs(db::Database& db,
                                                                          std::int64_t user_id);
[[nodiscard]] std::expected<void, std::string> put_user_emu_prefs(db::Database& db, std::int64_t user_id,
                                                                  const UserEmuPrefs& prefs);

[[nodiscard]] std::expected<void, std::string> set_game_variant_choice(
    db::Database& db, std::int64_t user_id, std::int64_t game_id, std::optional<std::int64_t> variant_id);

struct GameVariants {
    std::vector<api::RomVariant> items;  // najlepsza dla konta pierwsza
    std::optional<std::int64_t> chosen;  // wybór konta
};
// Wersje gry dla `GET /games/{id}`. Ukryte tylko przy `show_hidden_variants`, ale domyślna i wybrana zawsze.
[[nodiscard]] std::expected<GameVariants, std::string> list_game_variants(db::Database& db,
                                                                          std::int64_t user_id,
                                                                          std::int64_t game_id);

// Zestaw pakietów i dane startu gry. Emulator: gra na koncie > system na koncie > domyślny systemu. Gdy
// wybrany nie ma wersji na serwerze → `conflict`, bez próby innego emulatora (jego zapisy byłyby gdzie
// indziej). `game_id` (klucz gry) wypełnia wołający.
[[nodiscard]] std::expected<api::RuntimeResolution, ServiceError> resolve_game_runtime(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    std::optional<std::int64_t> requested_variant_id = std::nullopt);

// Wybór emulatora na koncie; brak wyboru = przywróć dziedziczenie. Wybór spoza opcji systemu →
// `validation_failed`.
[[nodiscard]] std::expected<void, ServiceError> set_game_emulator_choice(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    const std::optional<api::EmulatorChoice>& choice);
// Systemy z grami, ich emulatory i wybór: konta `user_id` (tylko emulatory, które serwer już ma) albo panelu,
// gdy brak konta (wszystkie z katalogu; wybrany serwer pobierze).
[[nodiscard]] std::expected<api::SystemEmulatorList, ServiceError> list_system_emulators(
    db::Database& db, std::optional<std::int64_t> user_id);
// Domyślny emulator systemu dla graczy bez własnego wyboru; null = kolejność z katalogu.
[[nodiscard]] std::expected<void, ServiceError> set_default_emulator(
    db::Database& db, std::string_view system_id, const std::optional<api::EmulatorChoice>& choice);
[[nodiscard]] std::expected<void, ServiceError> set_system_emulator_choice(
    db::Database& db, std::int64_t user_id, std::string_view system_id,
    const std::optional<api::EmulatorChoice>& choice);

}  // namespace es::srv::emu
