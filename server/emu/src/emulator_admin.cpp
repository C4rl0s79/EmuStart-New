#include "es/srv/emu/emulator_admin.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/emu/bios_store.hpp"
#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/release_source.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/library_root_store.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <algorithm>
#include <span>
#include <system_error>
#include <utility>

namespace es::srv::emu {

using api::ErrorCode;

namespace {

std::unexpected<ErrorCode> err(ErrorCode c) {
    return std::unexpected(c);
}

std::string hex_blob(std::span<const std::byte> b) {
    return crypto::to_hex({reinterpret_cast<const std::uint8_t*>(b.data()),  // NOLINT(*-reinterpret-cast)
                           b.size()});
}

std::string emulator_package_id(const EmulatorDef& def) {
    return "emu:" + def.id + ":" + std::string(api::to_string(release_channel(def)));
}

}  // namespace

app::AdminResult<api::AdminEmulatorList> EmulatorAdmin::list() {
    const auto items = needed_items(*db_, *catalog_);
    auto package = db_->prepare(
        "SELECT v.label, (SELECT SUM(m.size) FROM version_units u JOIN manifests m ON m.sha256 = "
        "u.manifest_sha256 WHERE u.version_id = v.id) FROM packages p JOIN package_versions v ON v.id = "
        "p.current_version_id WHERE p.id = ?1");
    auto release = db_->prepare(
        "SELECT id, version, sha256, hold_reason FROM emulator_releases WHERE emulator_id = ?1 AND state = "
        "?2 ORDER BY id DESC LIMIT 1");
    if (!items || !package || !release) {
        return err(ErrorCode::internal);
    }
    api::AdminEmulatorList out;
    for (const NeededItem& item : *items) {
        api::AdminEmulatorItem x;
        std::string package_id;
        if (item.core.empty()) {
            const auto def = std::ranges::find(catalog_->emulators, item.emulator_id, &EmulatorDef::id);
            x.id = def->id;
            x.title = def->display;
            x.source = def->source_ref;
            x.update_policy = def->update_policy;
            package_id = emulator_package_id(*def);
            const auto previous = store_->previous_version(package_id);
            if (!previous) {
                return err(ErrorCode::internal);
            }
            if (*previous) {
                x.previous_version = (*previous)->label;
            }
            for (const std::string_view state : {"current", "pending_approval"}) {
                if (!release->reset() || !release->bind_text(1, def->id) || !release->bind_text(2, state)) {
                    return err(ErrorCode::internal);
                }
                const auto row = release->step();
                if (!row) {
                    return err(ErrorCode::internal);
                }
                if (!*row) {
                    continue;
                }
                if (state == "current") {
                    x.release_id = release->column_int(0);
                } else {
                    x.pending_id = release->column_int(0);
                    x.pending_version = release->column_text(1);
                    x.pending_sha256 = hex_blob(release->column_blob(2));
                    x.hold_reason = api::parse<api::ReleaseHoldReason>(release->column_text(3));
                }
            }
        } else {
            const auto def = std::ranges::find(catalog_->cores, item.core, &CoreDef::name);
            x.id = item.core;
            x.core = true;
            x.title = def == catalog_->cores.end() ? item.core : def->display;
            x.source = item.core == kCapsimg ? std::string(kCapsimgRepo) : "buildbot.libretro.com";
            auto display = db_->prepare("SELECT display FROM cores WHERE name=?1");
            if (display && display->bind_text(1, item.core) && display->step().value_or(false)) {
                x.title = display->column_text(0);
            }
            x.update_policy = core_policy(*catalog_, item.core);
            package_id = core_package_id(item.core);
        }
        if (!package->reset() || !package->bind_text(1, package_id)) {
            return err(ErrorCode::internal);
        }
        const auto row = package->step();
        if (!row) {
            return err(ErrorCode::internal);
        }
        if (*row) {
            x.version = package->column_text(0);
            x.size = package->column_int(1);
        }
        if (x.core && x.version && x.update_policy == api::UpdatePolicy::manual) {
            auto waiting = infra::SettingsStore(*db_).text(core_waiting_key(item.core));
            if (!waiting) {
                return err(ErrorCode::internal);
            }
            if (*waiting && **waiting != *x.version) {
                x.pending_version = std::move(**waiting);
                x.hold_reason = api::ReleaseHoldReason::manual_policy;
            }
        }
        out.items.push_back(std::move(x));
    }
    return out;
}

app::AdminResult<EmulatorAdmin::Release> EmulatorAdmin::find(std::string_view emulator_id,
                                                             std::int64_t release_id) {
    auto s = db_->prepare(
        "SELECT version, state, sha256, COALESCE(package_version_id, 0) FROM emulator_releases WHERE id = ?1 "
        "AND emulator_id = ?2");
    if (!s || !s->bind_int(1, release_id) || !s->bind_text(2, emulator_id)) {
        return err(ErrorCode::internal);
    }
    const auto row = s->step();
    if (!row) {
        return err(ErrorCode::internal);
    }
    if (!*row) {
        return err(ErrorCode::not_found);
    }
    return Release{s->column_text(0), s->column_text(1), hex_blob(s->column_blob(2)), s->column_int(3)};
}

bool EmulatorAdmin::set_state(std::int64_t release_id, std::string_view state) {
    auto s = db_->prepare("UPDATE emulator_releases SET state = ?2 WHERE id = ?1");
    return s && s->bind_int(1, release_id) && s->bind_text(2, state) && s->step();
}

bool EmulatorAdmin::audit(std::string_view actor, std::string_view action, const std::string& detail) {
    return infra::AuditStore(*db_)
        .record(infra::AuditEntry{now_(), actor, action, std::nullopt, std::nullopt, detail})
        .has_value();
}

app::AdminResult<void> EmulatorAdmin::approve(std::string_view emulator_id, std::int64_t release_id,
                                              const api::ReleaseApprove& req, std::string_view actor) {
    const auto r = find(emulator_id, release_id);
    if (!r) {
        return err(r.error());
    }
    if (r->state != "pending_approval") {
        return err(ErrorCode::conflict);
    }
    if (r->sha256 != req.expected_sha256) {
        return err(ErrorCode::hash_mismatch);
    }
    if (!set_state(release_id, "approved") || !queue(api::ServerJobKind::emu_ingest, "") ||
        !audit(actor, "emulator.approve", std::string(emulator_id) + " " + r->version)) {
        return err(ErrorCode::internal);
    }
    return {};
}

app::AdminResult<void> EmulatorAdmin::reject(std::string_view emulator_id, std::int64_t release_id,
                                             std::string_view actor) {
    const auto r = find(emulator_id, release_id);
    if (!r) {
        return err(r.error());
    }
    if (r->state != "pending_approval") {
        return err(ErrorCode::conflict);
    }
    if (!set_state(release_id, "rejected") ||
        !audit(actor, "emulator.reject", std::string(emulator_id) + " " + r->version)) {
        return err(ErrorCode::internal);
    }
    std::error_code ec;  // plik zajęty zostaje: wersja odrzucona i tak nie będzie pakowana
    std::filesystem::remove_all(download_dir(downloads_, emulator_id, r->version), ec);
    return {};
}

app::AdminResult<void> EmulatorAdmin::revoke(std::string_view emulator_id, std::int64_t release_id,
                                             std::string_view actor) {
    const auto r = find(emulator_id, release_id);
    if (!r) {
        return err(r.error());
    }
    if (r->state != "current" || r->package_version == 0) {
        return err(ErrorCode::conflict);
    }
    // Bez poprzedniej wersji emulator zniknąłby z serwera.
    const auto def = std::ranges::find(catalog_->emulators, emulator_id, &EmulatorDef::id);
    if (def == catalog_->emulators.end()) {
        return err(ErrorCode::conflict);
    }
    const auto previous = store_->previous_version(emulator_package_id(*def));
    if (!previous) {
        return err(ErrorCode::internal);
    }
    if (!*previous) {
        return err(ErrorCode::conflict);
    }
    // Magazyn przywraca poprzednią wersję pakietu, więc jej wydanie też znowu jest `current`. Wszystko albo
    // nic.
    const auto release = [&] {
        if (!revoke_emulator_release(*db_, release_id, now_())) {
            return false;
        }
        auto back = db_->prepare(
            "UPDATE emulator_releases SET state = 'current' WHERE emulator_id = ?1 AND package_version_id IN "
            "(SELECT current_version_id FROM packages WHERE current_version_id IS NOT NULL)");
        return back && back->bind_text(1, emulator_id) && back->step() &&
               audit(actor, "emulator.revoke", std::string(emulator_id) + " " + r->version);
    };
    if (!store_->revoke_now(r->package_version, now_(), release)) {
        return err(ErrorCode::internal);
    }
    return {};
}

bool EmulatorAdmin::queue(api::ServerJobKind kind, std::string_view target, bool resume) {
    const auto now = now_();
    const auto id = jobs_->enqueue(kind, target, 0, now, now);
    return id && (resume ? jobs_->start(*id, now) : jobs_->run_now(*id, now)).has_value();
}

app::AdminResult<void> EmulatorAdmin::update_core(std::string_view core, std::string_view actor) {
    const auto items = needed_items(*db_, *catalog_);
    if (!items) {
        return err(ErrorCode::internal);
    }
    if (core.empty() || std::ranges::find(*items, core, &NeededItem::core) == items->end()) {
        return err(ErrorCode::not_found);
    }
    const std::string target = "core:" + std::string(core);
    if (!queue(api::ServerJobKind::emu_check, target, true) ||
        !audit(actor, "emulator.update_core", target)) {
        return err(ErrorCode::internal);
    }
    return {};
}

app::AdminResult<api::SystemEmulatorList> EmulatorAdmin::systems() {
    auto list = list_system_emulators(*db_, std::nullopt);
    if (!list) {
        return err(list.error().code);
    }
    return std::move(*list);
}

app::AdminResult<void> EmulatorAdmin::set_default(std::string_view system_id,
                                                  const std::optional<api::EmulatorChoice>& choice,
                                                  std::string_view actor) {
    if (const auto saved = set_default_emulator(*db_, system_id, choice); !saved) {
        return err(saved.error().code);
    }
    const std::string detail = std::string(system_id) + ": " +
                               (choice ? choice->core.value_or(choice->emulator) : std::string("katalog"));
    // Sam wybrany emulator: trwające sprawdzanie wszystkich mogło już minąć jego miejsce. Rdzenie są zawsze
    // na liście.
    const std::string target = choice && !choice->core ? choice->emulator : std::string();
    if ((choice && !queue(api::ServerJobKind::emu_check, target)) ||
        !audit(actor, "emulator.set_default", detail)) {
        return err(ErrorCode::internal);
    }
    return {};
}

app::AdminResult<void> EmulatorAdmin::scan(std::string_view system_id, std::string_view actor) {
    auto known = db_->prepare("SELECT 1 FROM systems WHERE id = ?1");
    if (!known || !known->bind_text(1, system_id)) {
        return err(ErrorCode::internal);
    }
    const auto row = known->step();
    if (!row) {
        return err(ErrorCode::internal);
    }
    if (!*row) {
        return err(ErrorCode::not_found);
    }
    const std::string target = std::string(kSystemScanTarget) + std::string(system_id);
    if (!queue(api::ServerJobKind::rom_index, target, true) ||
        !audit(actor, "library.scan_system", std::string(system_id))) {
        return err(ErrorCode::internal);
    }
    return {};
}

app::AdminResult<api::AdminBios> EmulatorAdmin::bios() {
    const auto folder = bios_folder(*db_);
    const auto items = bios_items(*db_, *store_, *catalog_);
    if (!folder || !items) {
        return err(ErrorCode::internal);
    }
    api::AdminBios out;
    if (*folder) {
        out.folder = common::utf8_of(**folder);
    }
    for (const BiosItem& x : *items) {
        if (!x.folder.empty() && x.size) {  // jeden wiersz na folder, nie kilkaset plików
            const std::string row = x.folder + "/*";
            auto it = std::ranges::find(out.items, row, &api::AdminBiosItem::path);
            if (it == out.items.end()) {
                api::AdminBiosItem whole;
                whole.path = row;
                whole.used_by = x.used_by;
                whole.size = 0;
                whole.state = api::BiosVerification::unverified;
                out.items.push_back(std::move(whole));
                it = std::prev(out.items.end());
            }
            *it->size += static_cast<std::int64_t>(*x.size);
            continue;
        }
        api::AdminBiosItem i;
        i.path = x.size ? common::utf8_of(x.source) : x.file.path;
        std::ranges::replace(i.path, '\\', '/');
        i.required = x.file.required;
        i.used_by = x.used_by;
        if (x.size) {
            i.size = static_cast<std::int64_t>(*x.size);
            i.state = !x.md5_ok   ? api::BiosVerification::unverified
                      : *x.md5_ok ? api::BiosVerification::verified
                                  : api::BiosVerification::mismatch;
        }
        out.items.push_back(std::move(i));
    }
    return out;
}

app::AdminResult<void> EmulatorAdmin::set_bios(const api::GogExtrasFolder& req, std::string_view actor) {
    std::optional<std::string> path;
    if (req.path) {
        const auto dir = infra::check_root_dir(common::path_of(*req.path));
        if (!dir) {
            return err(ErrorCode::invalid_path);
        }
        path = common::utf8_of(*dir);
    }
    if (!set_bios_folder(*db_, path) || !queue(api::ServerJobKind::emu_ingest, "") ||
        !audit(actor, "bios.folder", path ? "set" : "cleared")) {
        return err(ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::emu
