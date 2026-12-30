#include "es/cli/app/emu_launcher.hpp"

#include "es/cli/app/console_files.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/emu_input.hpp"
#include "es/cli/app/emu_session.hpp"
#include "es/common/path.hpp"

#include <array>
#include <cctype>
#include <ctime>
#include <format>
#include <utility>

namespace es::cli::app {

namespace {

constexpr std::array<std::string_view, 16> kPadButtons{
    "a", "b", "x", "y", "l", "r", "l2", "r2", "l3", "r3", "up", "down", "left", "right", "start", "select"};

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

// Rodziny bez przekierowania zapisów trzymają je w swoim katalogu (tryb przenośny).
std::filesystem::path save_path_of(std::string_view family, const std::filesystem::path& emu_dir,
                                   const std::filesystem::path& save_dir) {
    if (family == "dolphin") {
        return emu_dir / "User";
    }
    if (family == "ppsspp") {
        return emu_dir / "memstick" / "PSP";
    }
    if (family == "rpcs3") {
        return emu_dir / "dev_hdd0" / "home" / "00000001" / "savedata";
    }
    if (family == "vita3k") {
        return emu_dir / "portable" / "fs" / "ux0" / "user";
    }
    const bool redirected = family == "retroarch" || family == "duckstation" || family == "pcsx2" ||
                            family == "mgba" || family == "melonds" || family == "ares" || family == "snes9x";
    return redirected ? save_dir : emu_dir;
}

// Ścieżka z `/`: bez znaków ucieczki w TOML i w argumentach.
std::string slashed(const std::filesystem::path& p) {
    std::string out = common::utf8_of(p);
    std::ranges::replace(out, '\\', '/');
    return out;
}

// Główny plik BIOS-u PS2: wybrany przez gracza, jeśli jest w folderze, inaczej pierwszy `.bin`.
std::optional<std::string> ps2_bios(const std::filesystem::path& dir, const std::filesystem::path& ini) {
    std::error_code ec;
    if (const auto saved = read_ini_values(ini, {{"Filenames|BIOS", std::nullopt}})) {
        const std::string name = saved->at("Filenames|BIOS").value_or("");
        if (!name.empty() && std::filesystem::exists(dir / common::path_of(name), ec)) {
            return std::nullopt;
        }
    }
    std::optional<std::string> best;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = common::utf8_of(it->path().filename());
        if ((name.ends_with(".bin") || name.ends_with(".BIN")) && (!best || name < *best)) {
            best = name;
        }
    }
    return best;
}

}  // namespace

std::string playlist_name(std::string_view game_id, std::int64_t variant_id) {
    return safe_filename_part(game_id) + "_" + std::to_string(variant_id) + ".m3u";
}

std::expected<EmuLaunchSpec, std::string> prepare_emu_launch(const EmuLaunchRequest& req) {
    if (req.emulator_exe.empty()) {
        return std::unexpected("prepare_emu_launch: missing emulator_exe");
    }
    if (!req.menu && req.rom_path.empty() && req.multi_disc_paths.empty()) {
        return std::unexpected("prepare_emu_launch: missing rom_path");
    }

    const std::string fam = emu_family(common::utf8_of(req.emulator_exe.filename()));
    const std::filesystem::path emu_dir = req.emulator_exe.parent_path();
    if (!emu_dir.empty()) {
        if (const auto r = ensure_portable_mode(emu_dir, fam); !r) {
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
    if (req.multi_disc_paths.size() > 1 && emu_supports_m3u(common::utf8_of(req.emulator_exe.filename()))) {
        const auto m3u_path = req.config_dir / playlist_name(req.game_id, req.variant_id);
        if (const auto r = write_m3u_playlist(m3u_path, req.multi_disc_paths); !r) {
            return std::unexpected(r.error());
        }
        target_rom = m3u_path;
    } else if (target_rom.empty() && !req.menu) {
        target_rom = req.multi_disc_paths.front();
    }

    EmuLaunchSpec spec;
    spec.executable = req.emulator_exe;
    spec.working_dir = emu_dir;
    spec.family = fam;
    spec.effective_rom = target_rom;
    spec.save_path = save_path_of(fam, emu_dir, req.save_dir);

    if (fam == "retroarch") {
        if (req.keyboard) {
            // Bez tego RetroArch zamienia część klawiszy na przyciski pada i przechwytuje F1 oraz Esc.
            policy["input_auto_game_focus"] = "1";
            for (const int player : {1, 2}) {
                for (const std::string_view b : kPadButtons) {
                    policy[std::format("input_player{}_{}", player, b)] = "nul";
                }
            }
        }
        for (const auto& [k, v] :
             retroarch_pads(emu_dir, infra::player_pads(), infra::game_controllers(), policy)) {
            policy[k] = v;
        }
        if (req.achievements) {
            for (const auto& [k, v] : ra_retroarch(*req.achievements)) {
                policy[k] = v;
            }
        }
        const auto cfg_path = req.config_dir / "retroarch_append.cfg";
        if (const auto r =
                write_retroarch_appendconfig(cfg_path, req.save_dir, req.state_dir, req.bios_dir, policy);
            !r) {
            return std::unexpected(r.error());
        }
        const auto session = begin_retroarch_session(emu_dir, req.config_dir);
        if (!session) {
            return std::unexpected(session.error());
        }
        spec.append_cfg = cfg_path;
        spec.args = {"-f", "--config", common::utf8_of(*session)};
        if (req.core_dll && !req.core_dll->empty()) {
            spec.core_name = common::utf8_of(req.core_dll->stem());
            if (const auto r = ensure_core_defaults(emu_dir, spec.core_name); !r) {
                return std::unexpected(r.error());
            }
            spec.args.emplace_back("-L");
            spec.args.push_back(common::utf8_of(*req.core_dll));
        }
        spec.args.emplace_back("--appendconfig");
        spec.args.push_back(common::utf8_of(cfg_path));
        spec.args.push_back(req.menu ? "--menu" : common::utf8_of(target_rom));
        return spec;
    }

    // Pozostałe: polityka na stałe w pliku emulatora, foldery zapisów tylko na czas gry.
    std::error_code ec;
    std::filesystem::path ini;
    if (fam == "duckstation") {
        ini = emu_dir / "settings.ini";
        spec.session[ini] = {{"MemoryCards|Directory", common::utf8_of(req.save_dir)},
                             {"Folders|SaveStates", common::utf8_of(req.state_dir)}};
        policy["BIOS|SearchDirectory"] = common::utf8_of(req.bios_dir);
        if (!std::filesystem::exists(ini, ec)) {
            policy["Main|SettingsVersion"] = "3";  // bez wersji DuckStation przywraca domyślne i kreatora
        }
    } else if (fam == "pcsx2") {
        ini = emu_dir / "inis" / "PCSX2.ini";
        spec.session[ini] = {{"Folders|MemoryCards", common::utf8_of(req.save_dir)},
                             {"Folders|Savestates", common::utf8_of(req.state_dir)}};
        const auto bios = req.bios_dir / "pcsx2" / "bios";
        policy["Folders|Bios"] = common::utf8_of(bios);
        if (const auto name = ps2_bios(bios, ini)) {
            policy["Filenames|BIOS"] = *name;
        }
        if (!std::filesystem::exists(ini, ec)) {
            policy["UI|SettingsVersion"] = "1";
        }
    } else if (fam == "dolphin") {
        if (const auto r = apply_ini_overrides(emu_dir / "User" / "Config" / "Dolphin.ini", policy); !r) {
            return std::unexpected(r.error());
        }
    }
    if (fam == "xemu") {
        ini = emu_dir / "xemu.toml";
        policy["general|show_welcome"] = "false";
        policy["general.updates|check"] = "false";
        const auto quoted = [](const std::filesystem::path& p) { return "\"" + slashed(p) + "\""; };
        spec.session[ini] = {{"sys.files|bootrom_path", quoted(req.bios_dir / "mcpx_1.0.bin")},
                             {"sys.files|flashrom_path", quoted(req.bios_dir / "Complex_4627.bin")},
                             {"sys.files|hdd_path", quoted(req.console_disk)}};
    }
    if (!ini.empty()) {
        if (const auto r = apply_ini_overrides(ini, policy); !r) {
            return std::unexpected(r.error());
        }
    }

    const auto pads = infra::player_pads();
    spec.env = pad_environment(fam, pads);
    if (const auto r = prepare_emu_input(fam, emu_dir, pads); !r) {
        return std::unexpected(r.error());
    }

    if (req.achievements) {
        for (auto& [file, values] : ra_session(fam, emu_dir, *req.achievements, std::time(nullptr))) {
            spec.session[file].insert_range(values);
        }
    }
    // Bez tego zapis trafia obok gry, czyli przy grze z archiwum do folderu kasowanego po wyjściu.
    const std::string own_saves = slashed(req.save_dir);
    const std::string own_states = slashed(req.state_dir);
    if (fam == "mgba") {
        spec.args = {"-C", "savegamePath=" + own_saves, "-C", "savestatePath=" + own_states};
    } else if (fam == "ares") {
        spec.args = {"--setting", "Paths/Saves=" + own_saves + "/"};
        spec.args.append_range(ares_hotkey_args(emu_dir));
    } else if (fam == "melonds") {
        spec.session[emu_dir / "melonDS.toml"] = {{"Instance0|SaveFilePath", "\"" + own_saves + "\""},
                                                  {"Instance0|SavestatePath", "\"" + own_states + "\""}};
        // Na stałe, nie na czas gry: cofnięcie po wyjściu skasowałoby klawisz zmieniony w emulatorze.
        IniValues keys;
        for (const auto& [name, code] : melonds_hotkeys(emu_dir)) {
            keys["Instance0.Keyboard|" + name] = code;
        }
        if (const auto r = write_ini_values(emu_dir / "melonDS.toml", keys); !r) {
            return std::unexpected(r.error());
        }
    } else if (fam == "snes9x") {
        spec.session[emu_dir / "snes9x.conf"] = {
            {"Settings\\Win\\Files|Dir:SRAM", common::utf8_of(req.save_dir)},
            {"Settings\\Win\\Files|Dir:Savestates", common::utf8_of(req.state_dir)}};
    }
    if (req.menu) {
        // Zwykłe okno emulatora z jego menu. ares dostaje folder zapisów, żeby nie użył folderu ostatniej
        // gry.
        spec.args.resize(fam == "ares" ? 2 : 0);
        return spec;
    }
    if (fam == "xenia" && req.full_version) {
        spec.args.emplace_back("--license_mask=1");
    }
    spec.args.append_range(expand_emu_args(default_emu_args_template(fam), target_rom, req.bios_dir));
    if (fam == "xemu") {
        spec.args.back() = xemu_disc(target_rom);
    }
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
        !st->bind_text(5, common::utf8_of(req.config_dir))) {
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
    if (!st->bind_text(7, common::utf8_of(spec.save_path)) || !st->step()) {
        return std::unexpected("record_emu_save_location: step failed");
    }
    return {};
}

}  // namespace es::cli::app
