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

struct RuntimePackageInfo {
    std::string package_id;
    api::PackageKind kind = api::PackageKind::emulator;
    std::string index_sha256_hex;
    std::uint64_t total_size = 0;
    std::vector<std::string> systems;
    std::uint64_t games = 0;
};

struct UserEmuPrefs {
    std::vector<std::string> rom_regions = {"Europe", "World", "USA", "Japan"};
    std::vector<std::string> rom_languages = {"pl", "en"};
    bool prefer_translation = false;
    bool show_hidden_variants = false;
};

struct GameRuntimeInfo {
    std::int64_t game_id = 0;
    std::int64_t variant_id = 0;
    std::string system_id;
    std::string rom_package_id;
    std::string emulator_choice;  // np. "core:nestopia" albo "emu:duckstation"
    api::VariantChoiceSource choice_source = api::VariantChoiceSource::default_;
};

// Wszystkie pakiety `bios_set`, `emulator`, `emu_core` w wersji `current` (kolejność ADR 0018).
[[nodiscard]] std::expected<std::vector<RuntimePackageInfo>, std::string> list_runtime_packages(
    db::Database& db);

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

[[nodiscard]] std::expected<GameRuntimeInfo, std::string> resolve_game_runtime(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    std::optional<std::int64_t> requested_variant_id = std::nullopt);

}  // namespace es::srv::emu
