#pragma once
// Parser plików `.info` rdzeni libretro (port z EmuStartNXT/bios.py) i rejestr BIOS-ów (Etap 6b-5, ADR 0004).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

struct CoreInfoMeta {
    std::string display_version;
    std::vector<std::string> firmware_paths;
};

struct BiosRecord {
    std::int64_t id = 0;
    std::string system_id;
    std::string filename;
    crypto::Sha256Digest sha256{};
    std::uint64_t size = 0;
};

// Odczytuje `display_version` i bezpieczne `firmwareN_path` (bez `..` i ścieżek bezwzględnych).
[[nodiscard]] CoreInfoMeta parse_core_info(std::string_view info_text);

// Idempotentnie rejestruje plik BIOS w tabeli `bios_files`.
[[nodiscard]] std::expected<std::int64_t, std::string> register_bios_file(db::Database& db,
                                                                          std::string_view system_id,
                                                                          std::string_view filename,
                                                                          std::span<const std::uint8_t> bytes,
                                                                          std::int64_t now_ms);

[[nodiscard]] std::expected<std::vector<BiosRecord>, std::string> list_bios_for_system(
    db::Database& db, std::string_view system_id);

}  // namespace es::srv::emu
