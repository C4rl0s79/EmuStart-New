#include "es/cli/app/emu_launcher.hpp"

#include "es/cli/app/emu_config.hpp"

#include <cctype>
#include <utility>

namespace es::cli::app {

namespace {

std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string safe_filename_part(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c) != 0 || c == '.' || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "game" : out;
}

}  // namespace

std::expected<EmuLaunchSpec, std::string> prepare_emu_launch(const EmuLaunchRequest& req) {
    if (req.emulator_exe.empty()) {
        return std::unexpected("prepare_emu_launch: missing emulator_exe");
    }
    if (req.rom_path.empty() && req.multi_disc_paths.empty()) {
        return std::unexpected("prepare_emu_launch: missing rom_path");
    }

    const std::string fam = emu_family(to_utf8(req.emulator_exe.filename()));
    const std::filesystem::path emu_dir = req.emulator_exe.parent_path();
    if (!emu_dir.empty()) {
        if (const auto r = ensure_portable_mode(emu_dir); !r) {
            return std::unexpected(r.error());
        }
    }

    // Połącz domyślną politykę z nadpisaniami serwera/użytkownika (nadpisania wygrywają).
    auto policy = default_emu_policy(fam);
    for (const auto& [k, v] : req.policy_overrides) {
        policy[k] = v;
    }

    // Wybór ROM-u lub generowanie .m3u dla gier wielopłytowych.
    std::filesystem::path target_rom = req.rom_path;
    if (req.multi_disc_paths.size() > 1 && emu_supports_m3u(to_utf8(req.emulator_exe.filename()))) {
        const auto m3u_path = req.config_dir / (safe_filename_part(req.game_id) + "_" +
                                                std::to_string(req.variant_id) + ".m3u");
        if (const auto r = write_m3u_playlist(m3u_path, req.multi_disc_paths); !r) {
            return std::unexpected(r.error());
        }
        target_rom = m3u_path;
    } else if (target_rom.empty()) {
        target_rom = req.multi_disc_paths.front();
    }

    EmuLaunchSpec spec;
    spec.executable = req.emulator_exe;
    spec.working_dir = emu_dir;
    spec.family = fam;
    spec.effective_rom = target_rom;

    if (fam == "retroarch") {
        const auto cfg_path = req.config_dir / "retroarch_append.cfg";
        if (const auto r =
                write_retroarch_appendconfig(cfg_path, req.save_dir, req.state_dir, req.bios_dir, policy);
            !r) {
            return std::unexpected(r.error());
        }
        spec.args.emplace_back("-f");
        if (req.core_dll && !req.core_dll->empty()) {
            spec.core_name = to_utf8(req.core_dll->stem());
            spec.args.emplace_back("-L");
            spec.args.push_back(to_utf8(*req.core_dll));
        }
        spec.args.emplace_back("--appendconfig");
        spec.args.push_back(to_utf8(cfg_path));
        spec.args.push_back(to_utf8(target_rom));
        return spec;
    }

    // Standalone: przekierowanie zapisów/stanów przez INI (bez junctionów).
    if (fam == "duckstation") {
        policy["MemoryCards|Directory"] = to_utf8(req.save_dir);
        policy["Folders|SaveStates"] = to_utf8(req.state_dir);
        policy["BIOS|SearchDirectory"] = to_utf8(req.bios_dir);
        if (const auto r = apply_ini_overrides(emu_dir / "settings.ini", policy); !r) {
            return std::unexpected(r.error());
        }
    } else if (fam == "pcsx2") {
        policy["Folders|MemoryCards"] = to_utf8(req.save_dir);
        policy["Folders|Savestates"] = to_utf8(req.state_dir);
        policy["Folders|Bios"] = to_utf8(req.bios_dir);
        if (const auto r = apply_ini_overrides(emu_dir / "inis" / "PCSX2.ini", policy); !r) {
            return std::unexpected(r.error());
        }
    } else if (fam == "dolphin") {
        policy["General|WiiSDCardPath"] = to_utf8(req.save_dir / "sd.raw");
        if (const auto r = apply_ini_overrides(emu_dir / "User" / "Config" / "Dolphin.ini", policy); !r) {
            return std::unexpected(r.error());
        }
    }

    spec.args = expand_emu_args(default_emu_args_template(fam), target_rom);
    return spec;
}

std::expected<void, std::string> record_emu_save_location(db::Database& client_db,
                                                          const EmuLaunchRequest& req,
                                                          const EmuLaunchSpec& spec,
                                                          const std::optional<std::string>& serial) {
    auto st = client_db.prepare(
        "INSERT INTO save_locations(game_id, variant_id, emu_family, core, config_dir, serial, path) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7) "
        "ON CONFLICT(game_id, variant_id, emu_family, core) DO UPDATE SET "
        "config_dir=excluded.config_dir, serial=excluded.serial, path=excluded.path");
    if (!st) {
        return std::unexpected("record_emu_save_location: prepare failed");
    }
    if (!st->bind_text(1, req.game_id) || !st->bind_int(2, req.variant_id) ||
        !st->bind_text(3, spec.family) || !st->bind_text(4, spec.core_name) ||
        !st->bind_text(5, to_utf8(req.config_dir))) {
        return std::unexpected("record_emu_save_location: bind failed");
    }
    if (serial) {
        if (!st->bind_text(6, *serial)) {
            return std::unexpected("record_emu_save_location: bind serial failed");
        }
    } else {
        if (!st->bind_null(6)) {
            return std::unexpected("record_emu_save_location: bind null serial failed");
        }
    }
    if (!st->bind_text(7, to_utf8(req.save_dir)) || !st->step()) {
        return std::unexpected("record_emu_save_location: step failed");
    }
    return {};
}

}  // namespace es::cli::app
