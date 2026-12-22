#pragma once
// Weryfikacja wydań emulatorów, reguły stanów zapisu i cykl życia w DB (Etap 6b-5, ADR 0004/0017).

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/emu/catalogs.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::srv::emu {

// Allowlista hostów źródeł emulatorów (ADR 0004 T-28).
[[nodiscard]] std::span<const std::string_view> emu_allowed_hosts() noexcept;
[[nodiscard]] bool is_allowed_emu_host(std::string_view host) noexcept;

// Sprawdza skok wersji głównej > 1 dla semver `^\d+\.\d+\.\d+$` (ADR 0004 T-25).
[[nodiscard]] bool is_version_jump(std::string_view old_ver, std::string_view new_ver) noexcept;

struct ReleaseDecision {
    api::EmulatorReleaseState state = api::EmulatorReleaseState::pending_approval;
    std::optional<api::ReleaseHoldReason> hold_reason;
};

// Ocena nowego wydania wg ADR 0017 (`SavestateRules` + `UpdatePolicy` + `version_jump`).
[[nodiscard]] ReleaseDecision evaluate_release(const EmulatorDef& emu, std::string_view prev_version,
                                               std::string_view new_version, std::string_view prev_savestate,
                                               std::string_view new_savestate,
                                               std::string_view new_min_savestate = {},
                                               std::string_view compare_mode = "equal");

struct ReleaseRecord {
    std::string emulator_id;
    api::ReleaseChannel channel = api::ReleaseChannel::stable;
    std::string version;
    std::string source_url;
    std::string source_commit;
    crypto::Sha256Digest sha256{};
    api::VerificationMethod verified_by = api::VerificationMethod::github_digest;
    api::EmulatorReleaseState state = api::EmulatorReleaseState::pending_approval;
    std::optional<api::ReleaseHoldReason> hold_reason;
    std::string savestate_version;
};

// Zapisuje wydanie w `emulator_releases`. Jeśli ta sama wersja istnieje z innym SHA-256 → `rejected` (T-26).
[[nodiscard]] std::expected<std::int64_t, std::string> record_emulator_release(db::Database& db,
                                                                               const ReleaseRecord& rec,
                                                                               std::int64_t now_ms);

// Natychmiastowe wycofanie złego wydania (ADR 0017 T-86).
[[nodiscard]] std::expected<void, std::string> revoke_emulator_release(db::Database& db,
                                                                       std::int64_t release_id,
                                                                       std::int64_t now_ms);

}  // namespace es::srv::emu
