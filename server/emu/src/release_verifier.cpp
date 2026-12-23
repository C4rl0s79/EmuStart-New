#include "es/srv/emu/release_verifier.hpp"

#include "es/crypto/ct.hpp"
#include "es/srv/infra/audit_store.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <span>

namespace es::srv::emu {

namespace {

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::optional<std::array<std::uint64_t, 3>> parse_semver(std::string_view s) noexcept {
    if (!s.empty() && (s.front() == 'v' || s.front() == 'V')) {
        s.remove_prefix(1);
    }
    const auto d1 = s.find('.');
    if (d1 == std::string_view::npos) {
        return std::nullopt;
    }
    const auto d2 = s.find('.', d1 + 1);
    if (d2 == std::string_view::npos || s.find('.', d2 + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    std::array<std::uint64_t, 3> out{};
    const std::array<std::string_view, 3> parts = {s.substr(0, d1), s.substr(d1 + 1, d2 - d1 - 1),
                                                   s.substr(d2 + 1)};
    for (std::size_t i = 0; i < 3; ++i) {
        if (parts[i].empty()) {
            return std::nullopt;
        }
        const auto [ptr, ec] = std::from_chars(parts[i].data(), parts[i].data() + parts[i].size(), out[i]);
        if (ec != std::errc{} || ptr != parts[i].data() + parts[i].size()) {
            return std::nullopt;
        }
    }
    return out;
}

std::optional<std::uint64_t> parse_int_auto(std::string_view s) noexcept {
    if (s.empty()) {
        return std::nullopt;
    }
    int base = 10;
    if (s.starts_with("0x") || s.starts_with("0X")) {
        base = 16;
        s.remove_prefix(2);
    }
    if (s.empty()) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

}  // namespace

std::span<const std::string_view> emu_allowed_hosts() noexcept {
    // 6b-8b: `release-assets.githubusercontent.com` (przekierowanie pobrań GitHub od 2025), Dolphin i Eden
    // (ADR 0004, dopisek 2026-12-21). Jedna lista: sprawdzenie i klient HTTPS serwera.
    static constexpr std::array<std::string_view, 10> kHosts{"api.github.com",
                                                             "github.com",
                                                             "objects.githubusercontent.com",
                                                             "release-assets.githubusercontent.com",
                                                             "buildbot.libretro.com",
                                                             "raw.githubusercontent.com",
                                                             "dl.dolphin-emu.org",
                                                             "git.eden-emu.dev",
                                                             "stable.eden-emu.dev",
                                                             "gamesdb.launchbox-app.com"};
    return kHosts;
}

bool is_allowed_emu_host(std::string_view host) noexcept {
    const std::string h = lower_ascii(host);
    return std::ranges::find(emu_allowed_hosts(), std::string_view(h)) != emu_allowed_hosts().end();
}

bool is_version_jump(std::string_view old_ver, std::string_view new_ver) noexcept {
    const auto o = parse_semver(old_ver);
    const auto n = parse_semver(new_ver);
    if (!o || !n) {
        return false;
    }
    return (*n)[0] > (*o)[0] + 1;
}

ReleaseDecision evaluate_release(const EmulatorDef& emu, std::string_view prev_version,
                                 std::string_view new_version, std::string_view prev_savestate,
                                 std::string_view new_savestate, std::string_view new_min_savestate,
                                 std::string_view compare_mode) {
    // 0. Pierwsza wersja (poza MAME) od razu: nie ma jeszcze zapisów, które mogłaby zepsuć (decyzja
    // użytkownika 2026-12-22).
    if (prev_version.empty() && emu.family != api::EmulatorFamily::mame) {
        return {api::EmulatorReleaseState::approved, std::nullopt};
    }
    // 1. Polityka manual albo MAME -> zawsze ręczna decyzja (ADR 0017).
    if (emu.update_policy == api::UpdatePolicy::manual || emu.family == api::EmulatorFamily::mame ||
        emu.savestate_kind == api::SavestateRuleKind::manual) {
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::manual_policy};
    }
    // 2. Skok wersji głównej > 1 (T-25).
    if (!prev_version.empty() && is_version_jump(prev_version, new_version)) {
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::version_jump};
    }
    // 3. Brak stanów zapisu -> zawsze zgodne.
    if (emu.savestate_kind == api::SavestateRuleKind::none) {
        return {api::EmulatorReleaseState::approved, std::nullopt};
    }
    // 4. core_info_version: równe display_version = zgodne, zmiana lub brak = niepewność.
    if (emu.savestate_kind == api::SavestateRuleKind::core_info_version) {
        if (!prev_savestate.empty() && !new_savestate.empty() && prev_savestate == new_savestate) {
            return {api::EmulatorReleaseState::approved, std::nullopt};
        }
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_unknown};
    }
    // 5. source_constant: equal | min_version | major_minor (PCSX2: górne 16 bitów równe i nowa >= stara).
    if (prev_savestate.empty() || new_savestate.empty()) {
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_unknown};
    }
    if (compare_mode == "equal") {
        if (prev_savestate == new_savestate) {
            return {api::EmulatorReleaseState::approved, std::nullopt};
        }
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_incompatible};
    }
    const auto old_v = parse_int_auto(prev_savestate);
    const auto new_v = parse_int_auto(new_savestate);
    if (!old_v || !new_v) {
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_unknown};
    }
    if (compare_mode == "major_minor") {
        if (((*new_v >> 16U) == (*old_v >> 16U)) && (*new_v >= *old_v)) {
            return {api::EmulatorReleaseState::approved, std::nullopt};
        }
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_incompatible};
    }
    if (compare_mode == "min_version") {
        const auto min_v = parse_int_auto(new_min_savestate);
        if (!min_v) {
            return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_unknown};
        }
        if (*min_v <= *old_v) {
            return {api::EmulatorReleaseState::approved, std::nullopt};
        }
        return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_incompatible};
    }
    return {api::EmulatorReleaseState::pending_approval, api::ReleaseHoldReason::savestate_unknown};
}

std::expected<std::int64_t, std::string> record_emulator_release(db::Database& db, const ReleaseRecord& rec,
                                                                 std::int64_t now_ms) {
    // T-26: ta sama wersja z innym SHA-256 -> `rejected` i błąd.
    {
        auto chk = db.prepare(
            "SELECT id, sha256 FROM emulator_releases WHERE emulator_id=?1 AND channel=?2 AND version=?3");
        if (!chk || !chk->bind_text(1, rec.emulator_id) || !chk->bind_text(2, api::to_string(rec.channel)) ||
            !chk->bind_text(3, rec.version)) {
            return std::unexpected("record_emulator_release: check prepare/bind failed");
        }
        const auto row = chk->step();
        if (!row) {
            return std::unexpected("record_emulator_release: check step failed");
        }
        if (*row) {
            const std::int64_t id = chk->column_int(0);
            const auto existing_sha = chk->column_blob(1);
            const auto new_bytes = std::as_bytes(std::span(rec.sha256));
            if (existing_sha.size() != new_bytes.size() ||
                !crypto::ct_equal(
                    std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(existing_sha.data()),
                                                  existing_sha.size()),
                    std::span<const std::uint8_t>(rec.sha256))) {
                auto rej = db.prepare("UPDATE emulator_releases SET state='rejected' WHERE id=?1");
                if (rej && rej->bind_int(1, id)) {
                    [[maybe_unused]] const auto r = rej->step();
                }
                [[maybe_unused]] const auto logged = infra::AuditStore(db).record(
                    infra::AuditEntry{now_ms, "system", "emulator.hash_changed", std::nullopt, std::nullopt,
                                      rec.emulator_id + " " + rec.version});
                return std::unexpected("T-26: niezgodny SHA-256 dla istniejącej wersji " + rec.version);
            }
            return id;
        }
    }

    auto ins = db.prepare(
        "INSERT INTO emulator_releases(emulator_id, channel, version, source_url, source_commit, sha256, "
        "verified_by, state, hold_reason, savestate_version, fetched_at) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)");
    if (!ins || !ins->bind_text(1, rec.emulator_id) || !ins->bind_text(2, api::to_string(rec.channel)) ||
        !ins->bind_text(3, rec.version) || !ins->bind_text(4, rec.source_url) ||
        !ins->bind_text(5, rec.source_commit) || !ins->bind_blob(6, std::as_bytes(std::span(rec.sha256))) ||
        !ins->bind_text(7, api::to_string(rec.verified_by)) ||
        !ins->bind_text(8, api::to_string(rec.state))) {
        return std::unexpected("record_emulator_release: bind failed");
    }
    if (rec.hold_reason) {
        if (!ins->bind_text(9, api::to_string(*rec.hold_reason))) {
            return std::unexpected("record_emulator_release: bind hold_reason failed");
        }
    } else if (!ins->bind_null(9)) {
        return std::unexpected("record_emulator_release: bind null hold_reason failed");
    }
    if (!ins->bind_text(10, rec.savestate_version) || !ins->bind_int(11, now_ms) || !ins->step()) {
        return std::unexpected("record_emulator_release: insert failed");
    }
    return db.last_insert_rowid();
}

std::expected<void, std::string> revoke_emulator_release(db::Database& db, std::int64_t release_id,
                                                         std::int64_t now_ms) {
    auto st = db.prepare("UPDATE emulator_releases SET state='rejected', revoked_at=?1 WHERE id=?2");
    if (!st || !st->bind_int(1, now_ms) || !st->bind_int(2, release_id) || !st->step()) {
        return std::unexpected("revoke_emulator_release: update failed");
    }
    return {};
}

}  // namespace es::srv::emu
