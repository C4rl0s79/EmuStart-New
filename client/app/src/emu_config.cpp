#include "es/cli/app/emu_config.hpp"

#include "es/cli/infra/package_files.hpp"
#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/storage/atomic_file.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <fstream>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace es::cli::app {

namespace {

std::string lower_ascii(std::string_view sv) {
    std::string out(sv);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

struct EmuArgEntry {
    std::string_view family;
    std::string_view args;
};

constexpr std::array<EmuArgEntry, 21> kEmuArgs{{
    {"retroarch", "-f"},
    {"duckstation", "-fullscreen -nogui"},
    {"pcsx2", "-fullscreen -nogui"},
    {"rpcs3", "--no-gui --fullscreen"},
    {"dolphin", "-b -e"},
    {"cemu", "-f -g"},
    {"ares", "--fullscreen"},
    {"mgba", "-f"},
    {"ppsspp", "--fullscreen --pause-menu-exit"},
    {"azahar", "-f"},
    {"snes9x", "-fullscreen"},
    {"ryujinx", "--fullscreen"},
    {"xemu", "-full-screen -dvd_path %ROM%"},
    {"shadps4", "--fullscreen true -g %ROM%"},
    {"mame", "-rompath %ROMDIR%;%BIOSDIR%/mame/bios -skip_gameinfo %SET%"},
    {"flycast", "-config window:fullscreen=yes"},
    {"melonds", "-f"},
    {"xenia", "--fullscreen"},
    {"vita3k", "-F"},
    {"eden", "-f -g"},
    {"citron", "-f -g"},
}};

constexpr std::array<std::string_view, 9> kZipNative{
    "retroarch", "mame", "snes9x", "mgba", "ares", "melonds", "fceux", "mesen", "project64",
};

constexpr std::array<std::string_view, 10> kM3uSupport{
    "duckstation", "swanstation", "retroarch",    "mednafen",  "beetle",
    "mgba",        "ppsspp",      "pcsx_rearmed", "picodrive", "genesis_plus",
};

void replace_all(std::string& s, std::string_view from, std::string_view to) {
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

}  // namespace

std::string emu_family(std::string_view exe_name) {
    std::string stem = lower_ascii(common::utf8_of(std::filesystem::path(exe_name).stem()));
    for (const auto& e : kEmuArgs) {
        if (stem.find(e.family) != std::string::npos) {
            return std::string(e.family);
        }
    }
    constexpr std::array<std::string_view, 10> kExtra{
        "fceux", "mesen",   "project64", "eden",     "citron",
        "citra", "redream", "epsxe",     "mednafen", "teknoparrot",
    };
    for (const std::string_view fam : kExtra) {
        if (stem.find(fam) != std::string::npos) {
            return std::string(fam);
        }
    }
    return stem;
}

bool emu_zip_native(std::string_view exe_name) {
    const std::string fam = emu_family(exe_name);
    return std::ranges::find(kZipNative, fam) != kZipNative.end();
}

bool emu_supports_m3u(std::string_view exe_name) {
    const std::string stem = lower_ascii(common::utf8_of(std::filesystem::path(exe_name).stem()));
    return std::ranges::any_of(kM3uSupport,
                               [&](std::string_view k) { return stem.find(k) != std::string::npos; });
}

std::string_view default_emu_args_template(std::string_view family) {
    for (const auto& e : kEmuArgs) {
        if (e.family == family) {
            return e.args;
        }
    }
    return "";
}

std::vector<std::string> expand_emu_args(std::string_view args_template,
                                         const std::filesystem::path& rom_path,
                                         const std::filesystem::path& bios_dir) {
    const std::string rom_str = common::utf8_of(rom_path);
    const std::string rom_dir = common::utf8_of(rom_path.parent_path());
    const std::string set_name = common::utf8_of(rom_path.stem());

    const bool has_rom = args_template.find("%ROM%") != std::string_view::npos;
    const bool has_set = args_template.find("%SET%") != std::string_view::npos;

    std::vector<std::string> out;
    std::istringstream iss{std::string(args_template)};
    std::string tok;
    while (iss >> tok) {
        replace_all(tok, "%ROM%", rom_str);
        replace_all(tok, "%ROMDIR%", rom_dir);
        replace_all(tok, "%SET%", set_name);
        replace_all(tok, "%BIOSDIR%", common::utf8_of(bios_dir));
        out.push_back(std::move(tok));
    }
    if (!has_rom && !has_set) {
        out.push_back(rom_str);
    }
    return out;
}

std::map<std::string, std::string> default_emu_policy(std::string_view family) {
    if (family == "retroarch") {
        return {
            {"pause_nonactive", "true"},
            {"savestate_thumbnail_enable", "true"},
            {"quit_on_close_content", "2"},
            {"savestate_auto_index", "true"},
            // Stan przy wyjściu, razem z obrazkiem do listy zapisów; sam się nie wczytuje.
            {"savestate_auto_save", "true"},
            {"savestate_auto_load", "false"},
            {"input_joypad_driver", "xinput"},
            {"input_enable_hotkey_btn", "7"},
            {"input_menu_toggle_btn", "nul"},
            {"input_toggle_fast_forward_btn", "5"},
            {"input_save_state_btn", "3"},
            {"core_updater_auto_backup", "false"},
            // Home otwiera menu poleceniem od EmuStart; bez adresu RetroArch słuchałby całej sieci.
            {"network_cmd_enable", "true"},
            {"network_cmd_port", "55355"},
            {"network_cmd_bind_address", "127.0.0.1"},
            // Zapisy dokładnie w folderach podanych przez klienta, bez podfolderów rdzenia i treści.
            {"sort_savefiles_enable", "false"},
            {"sort_savestates_enable", "false"},
            {"sort_savefiles_by_content_enable", "false"},
            {"sort_savestates_by_content_enable", "false"},
            {"savefiles_in_content_dir", "false"},
            {"savestates_in_content_dir", "false"},
            // Select + góra/dół: numer stanu, R3: zrzut ekranu, L3: nagrywanie. Menu to Home.
            {"input_state_slot_increase_btn", "h0down"},
            {"input_state_slot_decrease_btn", "h0up"},
            {"input_screenshot_btn", "9"},
            {"input_recording_toggle_btn", "8"},
            {"input_exit_emulator_btn", "nul"},
        };
    }
    if (family == "duckstation") {
        return {
            {"Main|ConfirmPowerOff", "false"},
            {"Main|SetupWizardIncomplete", "false"},
            {"AutoUpdater|CheckAtStartup", "false"},
        };
    }
    if (family == "pcsx2") {
        return {
            {"UI|ConfirmShutdown", "false"},
            {"UI|SetupWizardIncomplete", "false"},
            {"AutoUpdater|CheckAtStartup", "false"},
        };
    }
    if (family == "dolphin") {
        return {
            {"Interface|ConfirmStop", "False"},
            {"Display|Fullscreen", "True"},  // Dolphin nie ma do tego opcji startu
            // Bez pytania o statystyki przy pierwszym starcie.
            {"Analytics|PermissionAsked", "True"},
            {"Analytics|Enabled", "False"},
            {"AutoUpdate|UpdateTrack", ""},
        };
    }
    return {};
}

std::expected<void, std::string> ensure_portable_mode(const std::filesystem::path& emu_dir,
                                                      std::string_view family) {
    struct Marker {
        std::string_view family;
        const char* name;
        bool directory;
    };
    static constexpr std::array<Marker, 11> kMarkers{{{"duckstation", "portable.txt", false},
                                                      {"dolphin", "portable.txt", false},
                                                      {"xenia", "portable.txt", false},
                                                      {"pcsx2", "portable.ini", false},
                                                      {"mgba", "portable.ini", false},
                                                      {"cemu", "portable", true},
                                                      {"vita3k", "portable", true},
                                                      {"eden", "user", true},
                                                      {"citron", "user", true},
                                                      {"azahar", "user", true},
                                                      {"shadps4", "user", true}}};
    const auto it = std::ranges::find(kMarkers, family, &Marker::family);
    if (it == kMarkers.end()) {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(it->directory ? emu_dir / it->name : emu_dir, ec);
    if (ec) {
        return std::unexpected("ensure_portable_mode: mkdir failed: " + ec.message());
    }
    if (!it->directory && !std::filesystem::exists(emu_dir / it->name, ec)) {
        std::ofstream f(emu_dir / it->name, std::ios::binary | std::ios::trunc);
        if (!f) {
            return std::unexpected("ensure_portable_mode: cannot create marker");
        }
    }
    return {};
}

std::expected<void, std::string> write_retroarch_appendconfig(
    const std::filesystem::path& cfg_path, const std::filesystem::path& save_dir,
    const std::filesystem::path& state_dir, const std::filesystem::path& bios_dir,
    const std::map<std::string, std::string>& policy_overrides) {
    std::error_code ec;
    std::filesystem::create_directories(cfg_path.parent_path(), ec);
    std::filesystem::create_directories(save_dir, ec);
    std::filesystem::create_directories(state_dir, ec);
    std::filesystem::create_directories(bios_dir, ec);

    std::ofstream f(cfg_path, std::ios::binary | std::ios::trunc);
    if (!f) {
        return std::unexpected("write_retroarch_appendconfig: cannot open cfg");
    }
    f << "savefile_directory = \"" << common::utf8_of(save_dir) << "\"\n";
    f << "savestate_directory = \"" << common::utf8_of(state_dir) << "\"\n";
    f << "system_directory = \"" << common::utf8_of(bios_dir) << "\"\n";
    for (const auto& [k, v] : policy_overrides) {
        if (k.find('|') != std::string::npos) {
            continue;
        }
        f << k << " = \"" << v << "\"\n";
    }
    if (!f) {
        return std::unexpected("write_retroarch_appendconfig: write failed");
    }
    return {};
}

namespace {

std::string trimmed(std::string_view s) {
    const auto first = s.find_first_not_of(" \t");
    return first == std::string_view::npos
               ? std::string()
               : std::string(s.substr(first, s.find_last_not_of(" \t") - first + 1));
}

std::vector<std::string> read_lines(const std::filesystem::path& path) {
    std::vector<std::string> lines;
    std::ifstream in(path, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (line.ends_with('\r')) {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

// Wywołuje `fn(sekcja, klucz albo "", wartość, wiersz)` dla każdego wiersza; nagłówek sekcji ma pusty klucz.
template <class Fn>
void each_line(const std::vector<std::string>& lines, Fn fn) {
    std::string section;
    for (const std::string& line : lines) {
        const std::string t = trimmed(line);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            section = t.substr(1, t.size() - 2);
            fn(section, std::string(), std::string(), line, true);
            continue;
        }
        const std::size_t eq = line.find('=');
        const bool pair = eq != std::string::npos && !t.starts_with('#') && !t.starts_with(';');
        fn(section, pair ? trimmed(std::string_view(line).substr(0, eq)) : std::string(),
           pair ? trimmed(std::string_view(line).substr(eq + 1)) : std::string(), line, false);
    }
}

std::string full_key(const std::string& section, const std::string& key) {
    return section.empty() ? key : section + "|" + key;
}

}  // namespace

std::map<std::string, std::string> read_ini_section(const std::filesystem::path& path,
                                                    std::string_view section) {
    std::map<std::string, std::string> out;
    each_line(read_lines(path), [&](const std::string& in, const std::string& key, const std::string& value,
                                    const std::string&, bool) {
        if (!key.empty() && in == section) {
            out.try_emplace(key, value);
        }
    });
    return out;
}

std::expected<IniValues, std::string> read_ini_values(const std::filesystem::path& ini_path,
                                                      const IniValues& keys) {
    IniValues out;
    for (const auto& [k, v] : keys) {
        out[k] = std::nullopt;
    }
    std::error_code ec;
    if (std::filesystem::exists(ini_path, ec) && !std::ifstream(ini_path, std::ios::binary)) {
        return std::unexpected("ustawienia emulatora: nie można odczytać pliku");
    }
    each_line(read_lines(ini_path), [&](const std::string& section, const std::string& key,
                                        const std::string& value, const std::string&, bool) {
        if (const auto it = key.empty() ? out.end() : out.find(full_key(section, key));
            it != out.end() && !it->second) {
            it->second = value;
        }
    });
    return out;
}

std::expected<void, std::string> write_ini_values(const std::filesystem::path& ini_path,
                                                  const IniValues& values) {
    std::error_code ec;
    if (std::filesystem::exists(ini_path, ec) && !std::ifstream(ini_path, std::ios::binary)) {
        return std::unexpected("ustawienia emulatora: nie można odczytać pliku");
    }
    std::map<std::string, std::map<std::string, std::string>> missing;  // sekcja → klucze do dopisania
    for (const auto& [k, v] : values) {
        if (v) {
            const std::size_t bar = k.find('|');
            missing[bar == std::string::npos ? "" : k.substr(0, bar)]
                   [bar == std::string::npos ? k : k.substr(bar + 1)] = *v;
        }
    }
    std::vector<std::string> out;
    const auto flush = [&](const std::string& section) {
        const auto it = missing.find(section);
        if (it == missing.end()) {
            return;
        }
        for (const auto& [k, v] : it->second) {
            out.push_back(std::format("{} = {}", k, v));
        }
        missing.erase(it);
    };
    std::string current;
    each_line(read_lines(ini_path), [&](const std::string& section, const std::string& key,
                                        const std::string&, const std::string& line, bool header) {
        if (header) {
            flush(current);
            current = section;
        }
        const auto want = key.empty() ? values.end() : values.find(full_key(section, key));
        if (want == values.end()) {
            out.push_back(line);
            return;
        }
        if (!want->second) {
            return;
        }
        // Drugi raz ten sam klucz w sekcji znika: obowiązuje jedna wartość.
        if (const auto sec = missing.find(section); sec != missing.end() && sec->second.erase(key) != 0) {
            out.push_back(std::format("{} = {}", key, *want->second));
        }
    });
    flush(current);
    for (const auto& [section, keys] : missing) {
        if (keys.empty()) {
            continue;
        }
        if (section.empty()) {
            for (const auto& [k, v] : keys) {
                out.insert(out.begin(), std::format("{} = {}", k, v));
            }
            continue;
        }
        out.push_back("[" + section + "]");
        for (const auto& [k, v] : keys) {
            out.push_back(std::format("{} = {}", k, v));
        }
    }
    std::filesystem::create_directories(ini_path.parent_path(), ec);
    std::filesystem::path tmp = ini_path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        for (const std::string& l : out) {
            f << l << "\n";
        }
        f.flush();
        if (!f) {
            return std::unexpected("ustawienia emulatora: zapis nieudany");
        }
    }
    std::filesystem::rename(tmp, ini_path, ec);
    if (ec) {
        return std::unexpected("ustawienia emulatora: " + ec.message());
    }
    return {};
}

std::map<std::string, std::string> read_flat_config(const std::filesystem::path& path) {
    std::map<std::string, std::string> out;
    each_line(read_lines(path), [&](const std::string&, const std::string& key, const std::string& value,
                                    const std::string&, bool) {
        if (!key.empty()) {
            out[key] = value;
        }
    });
    return out;
}

std::expected<void, std::string> ensure_core_defaults(const std::filesystem::path& emu_dir,
                                                      std::string_view core_name) {
    std::string_view folder;
    std::string key;
    std::string value;
    if (core_name == "flycast_libretro") {
        folder = "Flycast";
        key = "reicast_per_content_vmus";
        value = "\"VMU A1\"";
    } else if (core_name == "pcsx2_libretro") {
        folder = "LRPS2";
        key = "pcsx2_shared_memory_cards";
        value = "\"disabled\"";
    } else {
        return {};
    }
    // RetroArch czyta plik rdzenia, a gdy go nie ma, wspólny.
    std::filesystem::path file = emu_dir / "config" / folder / (std::string(folder) + ".opt");
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        file = emu_dir / "retroarch-core-options.cfg";
    }
    const auto current = read_ini_values(file, {{key, std::nullopt}});
    if (!current) {
        return std::unexpected(current.error());
    }
    return current->at(key) ? std::expected<void, std::string>{} : write_ini_values(file, {{key, value}});
}

std::expected<void, std::string> apply_ini_overrides(
    const std::filesystem::path& ini_path, const std::map<std::string, std::string>& section_key_values) {
    IniValues values;
    for (const auto& [k, v] : section_key_values) {
        if (k.contains('|')) {
            values[k] = v;
        }
    }
    return write_ini_values(ini_path, values);
}

std::expected<void, std::string> write_m3u_playlist(const std::filesystem::path& m3u_path,
                                                    const std::vector<std::filesystem::path>& disc_paths) {
    if (disc_paths.empty()) {
        return std::unexpected("write_m3u_playlist: empty disc list");
    }
    std::error_code ec;
    std::filesystem::create_directories(m3u_path.parent_path(), ec);
    std::ofstream f(m3u_path, std::ios::binary | std::ios::trunc);
    if (!f) {
        return std::unexpected("write_m3u_playlist: cannot open m3u");
    }
    const auto base = m3u_path.parent_path();
    for (const auto& d : disc_paths) {
        // Bez pytania dysku: `relative` na niektórych woluminach zawodzi. `/` czyta też Linux (Batocera).
        const auto rel = d.lexically_relative(base);
        f << common::utf8_of((rel.empty() ? d : rel).generic_u8string()) << "\n";
    }
    if (!f) {
        return std::unexpected("write_m3u_playlist: write failed");
    }
    return {};
}

std::expected<bool, std::string> link_or_copy_rom(const std::filesystem::path& src,
                                                  const std::filesystem::path& dst) {
    std::error_code ec;
    std::filesystem::create_directories(dst.parent_path(), ec);
    if (std::filesystem::exists(dst, ec)) {
        std::filesystem::remove(dst, ec);
    }
#ifdef _WIN32
    if (::CreateHardLinkW(dst.c_str(), src.c_str(), nullptr) != 0) {
        return true;  // hardlink utworzony
    }
#endif
    // Docelowa nazwa dopiero dla całego pliku: po zaniku prądu niepełna kopia nie udaje gotowej.
    std::filesystem::path part = dst;
    part += ".es-part";
    std::filesystem::copy_file(src, part, std::filesystem::copy_options::overwrite_existing, ec);
    if (!ec && !storage::flush_file(part)) {
        ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec) {
        std::filesystem::rename(part, dst, ec);
    }
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        return std::unexpected("link_or_copy_rom: copy failed: " + common::error_text(ec));
    }
    return false;  // fallback na kopię
}

void share_file(const std::filesystem::path& src, const std::filesystem::path& dst) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src, ec) || std::filesystem::equivalent(src, dst, ec)) {
        return;
    }
    if (!std::filesystem::exists(dst, ec)) {
        [[maybe_unused]] const auto made = link_or_copy_rom(src, dst);
        return;
    }
    const auto size = infra::size_of(src);
    if (!size || infra::size_of(dst) != size) {
        return;
    }
    const auto a = infra::sha256_file(src);
    const auto b = infra::sha256_file(dst);
    if (!a || !b || *a != *b) {
        return;
    }
    // Najpierw dowiązanie obok, potem podmiana nazwy: `dst` istnieje przez cały czas.
    std::filesystem::path fresh = dst;
    fresh += ".es-link";
    std::filesystem::remove(fresh, ec);
    std::filesystem::create_hard_link(src, fresh, ec);
    if (!ec) {
        std::filesystem::rename(fresh, dst, ec);
        if (ec) {  // plik otwarty w emulatorze: następnym razem
            std::filesystem::remove(fresh, ec);
        }
    }
}

}  // namespace es::cli::app
