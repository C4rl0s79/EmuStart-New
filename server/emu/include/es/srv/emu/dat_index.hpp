#pragma once
// Parser DAT (No-Intro / Redump / MAME XML) i rozstrzyganie tożsamości ROM-ów (Etap 6b-4, ADR 0005).

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::emu {

struct DatEntry {
    std::string name;      // nazwa gry w DAT
    std::string set_name;  // nazwa zestawu (arcade / cloneof lub name)
    std::string serial;    // opcjonalny serial płyty (Redump)
    std::uint64_t size = 0;
    std::uint32_t crc32 = 0;
    std::optional<crypto::Sha1Digest> sha1;
};

struct RomIdentityMatch {
    api::RomIdentityMethod method = api::RomIdentityMethod::name;
    std::string value;
    std::string matched_name;
};

// Parsuje plik Logiqx XML DAT (`<game>` / `<machine>`, `<rom>`, `<serial>`).
[[nodiscard]] std::vector<DatEntry> parse_logiqx_dat(std::string_view xml_text);

// Zapisuje źródło DAT do `dat_sources` i jego wpisy do `dat_entries`; zwraca `dat_id`.
[[nodiscard]] std::expected<std::int64_t, std::string> load_dat_to_db(db::Database& db, api::DatKind kind,
                                                                      std::string_view system_id,
                                                                      std::string_view version,
                                                                      std::string_view xml_text,
                                                                      std::int64_t now_ms);

// Rozstrzyga tożsamość ROM-u w kolejności ADR 0005:
// dat_sha1 -> dat_crc32_size -> arcade_set -> disc_serial -> file_sha256 -> name.
[[nodiscard]] std::expected<RomIdentityMatch, std::string> resolve_rom_identity(
    db::Database& db, std::string_view system_id, const std::optional<crypto::Sha1Digest>& sha1,
    std::optional<std::uint32_t> crc32, std::optional<std::uint64_t> size, std::string_view arcade_set,
    std::string_view serial, const std::optional<crypto::Sha256Digest>& file_sha256,
    std::string_view fallback_name);

}  // namespace es::srv::emu
