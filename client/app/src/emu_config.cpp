#include "es/cli/app/emu_config.hpp"

#include "es/common/path.hpp"

#include <algorithm>
#include <array>
#include <cctype>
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

constexpr std::array<EmuArgEntry, 19> kEmuArgs{{
    {"retroarch", "-f"},
    {"duckstation", "-fullscreen -nogui"},
    {"pcsx2", "-fullscreen -nogui"},
    {"rpcs3", "--no-gui"},
    {"dolphin", "-b -e"},
    {"cemu", "-f -g"},
    {"ares", "--fullscreen"},
    {"mgba", "-f"},
    {"ppsspp", "--fullscreen --escape-exit"},
    {"azahar", "-f"},
    {"snes9x", "-fullscreen"},
    {"ryujinx", "--fullscreen"},
    {"xemu", "-full-screen -dvd_path %ROM%"},
    {"shadps4", "--fullscreen true -g %ROM%"},
    {"mame", "-rompath %ROMDIR% -skip_gameinfo %SET%"},
    {"flycast", ""},
    {"melonds", "-f"},
    {"xenia", "--fullscreen"},
    {"vita3k", "-F"},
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
                                         const std::filesystem::path& rom_path) {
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
            {"input_joypad_driver", "xinput"},
            {"input_enable_hotkey_btn", "7"},
            {"input_menu_toggle_btn", "0"},
            {"input_toggle_fast_forward_btn", "5"},
            {"input_save_state_btn", "3"},
            {"core_updater_auto_backup", "false"},
            // Zapisy dokładnie w folderach podanych przez klienta, bez podfolderów rdzenia i treści.
            {"sort_savefiles_enable", "false"},
            {"sort_savestates_enable", "false"},
            {"sort_savefiles_by_content_enable", "false"},
            {"sort_savestates_by_content_enable", "false"},
            {"savefiles_in_content_dir", "false"},
            {"savestates_in_content_dir", "false"},
        };
    }
    if (family == "duckstation") {
        return {
            {"Main|ConfirmPowerOff", "false"},
            {"AutoUpdater|CheckAtStartup", "false"},
        };
    }
    if (family == "pcsx2") {
        return {
            {"UI|ConfirmShutdown", "false"},
            {"AutoUpdater|CheckAtStartup", "false"},
        };
    }
    if (family == "dolphin") {
        return {
            {"Interface|ConfirmStop", "False"},
            {"AutoUpdate|UpdateTrack", ""},
        };
    }
    return {};
}

std::expected<void, std::string> ensure_portable_mode(const std::filesystem::path& emu_dir,
                                                      std::string_view family) {
    if (family != "duckstation" && family != "dolphin" && family != "pcsx2") {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(emu_dir, ec);
    if (ec) {
        return std::unexpected("ensure_portable_mode: mkdir failed: " + ec.message());
    }
    const auto marker = emu_dir / (family == "pcsx2" ? "portable.ini" : "portable.txt");
    if (!std::filesystem::exists(marker, ec)) {
        std::ofstream f(marker, std::ios::binary | std::ios::trunc);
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

std::expected<void, std::string> apply_ini_overrides(
    const std::filesystem::path& ini_path, const std::map<std::string, std::string>& section_key_values) {
    std::map<std::string, std::map<std::string, std::string>> want;
    for (const auto& [sk, val] : section_key_values) {
        const std::size_t bar = sk.find('|');
        if (bar == std::string::npos) {
            continue;
        }
        want[sk.substr(0, bar)][sk.substr(bar + 1)] = val;
    }

    std::vector<std::string> lines;
    if (std::ifstream in(ini_path, std::ios::binary); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
        }
    }

    std::vector<std::string> out;
    std::string cur_sec;
    auto flush_missing = [&](const std::string& sec) {
        if (auto it = want.find(sec); it != want.end()) {
            for (const auto& [k, v] : it->second) {
                std::string row = k;
                row += " = ";
                row += v;
                out.push_back(std::move(row));
            }
            want.erase(it);
        }
    };

    for (const std::string& line : lines) {
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            if (!cur_sec.empty()) {
                flush_missing(cur_sec);
            }
            cur_sec = line.substr(1, line.size() - 2);
            out.push_back(line);
            continue;
        }
        const std::size_t eq = line.find('=');
        if (!cur_sec.empty() && eq != std::string::npos) {
            std::string key = line.substr(0, eq);
            while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back())) != 0) {
                key.pop_back();
            }
            while (!key.empty() && std::isspace(static_cast<unsigned char>(key.front())) != 0) {
                key.erase(key.begin());
            }
            if (auto sit = want.find(cur_sec); sit != want.end()) {
                if (auto kit = sit->second.find(key); kit != sit->second.end()) {
                    out.push_back(key + " = " + kit->second);
                    sit->second.erase(kit);
                    continue;
                }
            }
        }
        out.push_back(line);
    }
    if (!cur_sec.empty()) {
        flush_missing(cur_sec);
    }
    for (const auto& [sec, kvs] : want) {
        if (kvs.empty()) {
            continue;
        }
        out.push_back("[" + sec + "]");
        for (const auto& [k, v] : kvs) {
            std::string row = k;
            row += " = ";
            row += v;
            out.push_back(std::move(row));
        }
    }

    std::error_code ec;
    std::filesystem::create_directories(ini_path.parent_path(), ec);
    std::ofstream f(ini_path, std::ios::binary | std::ios::trunc);
    if (!f) {
        return std::unexpected("apply_ini_overrides: cannot open ini");
    }
    for (const std::string& l : out) {
        f << l << "\n";
    }
    if (!f) {
        return std::unexpected("apply_ini_overrides: write failed");
    }
    return {};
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
        const auto rel = std::filesystem::relative(d, base, ec);
        f << common::utf8_of(ec || rel.empty() ? d : rel) << "\n";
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
    std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        return std::unexpected("link_or_copy_rom: copy failed: " + ec.message());
    }
    return false;  // fallback na kopię
}

}  // namespace es::cli::app
