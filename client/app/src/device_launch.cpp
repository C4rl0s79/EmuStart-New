#include "es/cli/app/device_launch.hpp"

#include "es/cli/app/save_sync.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"
#include "es/storage/atomic_file.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace {

// Bez tego RetroArch na Androidzie po zamknięciu gry zostaje w swoim menu i nie wraca do programu.
constexpr std::string_view kQuit = "quit_on_close_content";
constexpr std::streamoff kMaxConfig = 1'048'576;

std::string key_of(std::string_view line) {
    const auto from = line.find_first_not_of(" \t");
    const auto eq = line.find('=');
    if (from == std::string_view::npos || eq == std::string_view::npos || line[from] == '#') {
        return {};
    }
    line = line.substr(from, eq - from);
    return std::string(line.substr(0, line.find_last_not_of(" \t") + 1));
}

// Ustawienia, które gracz trzyma w samym RetroArchu; plik leży we wspólnej pamięci.
bool kept(std::string_view key) {
    constexpr std::array<std::string_view, 12> kNot{kQuit,
                                                    "network_cmd_",
                                                    "stdin_cmd_enable",
                                                    "network_remote_",
                                                    "cheevos_password",
                                                    "cheevos_token",
                                                    "netplay_password",
                                                    "netplay_spectate_password",
                                                    "libretro_",
                                                    "audio_dsp_plugin",
                                                    "audio_filter_dir",
                                                    "video_filter"};
    return !key.empty() &&
           std::ranges::none_of(kNot, [&](std::string_view no) { return key.starts_with(no); });
}

// `Beetle PSX HW` i `mednafen_psx_hw` to ten sam rdzeń: RetroArch nazywa foldery inaczej niż biblioteki.
std::string core_folder(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c + 32);
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out += c;
        }
    }
    constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kNames{
        {{"mednafenwswan", "beetlewonderswan"},
         {"mednafenngp", "beetleneopop"},
         {"fbneo", "finalburnneo"},
         {"np2kai", "nekoprojectiikai"},
         {"gw", "gamewatch"},
         {"mupen64plusnextgles3", "mupen64plusnext"}}};
    for (const auto& [id, folder] : kNames) {
        if (out == id) {
            return std::string(folder);
        }
    }
    if (out.starts_with("mednafen")) {
        out.replace(0, 8, "beetle");
    }
    return out;
}

// `Gra.srm`, `Gra.state3`, `Gra.state.auto.png` należą do gry `Gra`, a `Gra 2.srm` nie.
bool of_game(const std::string& name, const std::string& stem, bool states) {
    if (!name.starts_with(stem + ".")) {
        return false;
    }
    const std::string rest = name.substr(stem.size() + 1);
    if (states) {
        return rest.starts_with("state");
    }
    constexpr std::array<std::string_view, 14> kSaves{"srm", "sav", "rtc", "eep", "fla", "mpk", "sra",
                                                      "nv",  "mcr", "bkr", "bcr", "brm", "dsv", "ram"};
    return std::ranges::contains(kSaves, rest);
}

}  // namespace

ClientResult<std::size_t> copy_own_saves(const std::filesystem::path& retroarch, const std::string& core,
                                         const std::string& system, const std::string& stem,
                                         const std::filesystem::path& to, const std::string& as) {
    namespace fs = std::filesystem;
    std::size_t copied = 0;
    for (const bool states : {false, true}) {
        const fs::path home = retroarch / (states ? "states" : "saves");
        std::vector<fs::path> places{home};
        std::error_code ec;
        for (fs::directory_iterator it(home, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = common::utf8_of(it->path().filename());
            if (it->is_directory(ec) && !common::is_link(it->path()) &&
                (core_folder(name) == core_folder(core) || (!states && name == system))) {
                places.push_back(it->path());
            }
        }
        const fs::path target = states ? to / "states" : to;
        for (const fs::path& place : places) {
            ec.clear();
            for (fs::directory_iterator it(place, ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = common::utf8_of(it->path().filename());
                if (!it->is_regular_file(ec) || common::is_link(it->path()) || !of_game(name, stem, states)) {
                    continue;
                }
                const fs::path file = target / common::path_of(as + name.substr(stem.size()));
                const auto had = common::file_stamp(file);
                const auto have = common::file_stamp(it->path());
                if (!have || have->size > api::kMaxSaveBundle || (had && had->ticks >= have->ticks)) {
                    continue;  // ta sama gra w dwóch miejscach: nowszy plik
                }
                std::error_code bad;
                fs::create_directories(target, bad);
                if (!bad) {
                    fs::copy_file(it->path(), file, fs::copy_options::overwrite_existing, bad);
                }
                if (bad || !flush_file(file) || !copy_mtime(it->path(), file)) {
                    return std::unexpected(
                        ClientError{ClientErrc::disk, "nie udało się skopiować zapisu z RetroArch: " + name});
                }
                copied += had ? 0 : 1;
            }
        }
    }
    return copied;
}

ClientResult<DeviceGame> device_game(const api::RuntimeResolution& runtime) {
    DeviceGame out;
    if (runtime.launch_profile.family == api::EmulatorFamily::pcsx2) {
        out.family = "armsx2";
        return out;
    }
    out.family = "retroarch";
    if (runtime.core) {  // `core:<nazwa>:<kanał>`
        const auto first = runtime.core->find(':');
        const auto last = runtime.core->rfind(':');
        if (first != last) {
            out.core = runtime.core->substr(first + 1, last - first - 1);
        }
    } else {
        const auto option = std::ranges::find_if(
            runtime.options, [](const api::EmulatorOption& o) { return o.choice.core.has_value(); });
        if (option != runtime.options.end()) {
            out.core = option->choice.core.value_or("");
        }
    }
    // Nazwa trafia do ścieżki biblioteki, którą ładuje RetroArch.
    if (out.core.empty() || !std::ranges::all_of(out.core, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        })) {
        return std::unexpected(ClientError{
            ClientErrc::protocol, "gry z tego systemu nie mają jeszcze emulatora na tym urządzeniu"});
    }
    out.save_core = out.core + "_libretro";
    if (out.core == "mupen64plus_next") {
        out.core = "mupen64plus_next_gles3";  // tak nazywa się na Androidzie
    }
    return out;
}

ClientResult<void> write_player_config(const std::filesystem::path& file, const std::string& original,
                                       const std::map<std::string, std::string>& launch) {
    std::string text;
    std::error_code ec;
    if (std::filesystem::exists(file, ec) || ec) {
        std::ifstream in(file, std::ios::ate);
        if (ec || !in || in.tellg() > kMaxConfig) {
            return std::unexpected(ClientError{
                ClientErrc::disk, "nie udało się odczytać ustawień RetroArch: " + common::utf8_of(file)});
        }
        in.seekg(0);
        for (std::string line; std::getline(in, line);) {
            if (const std::string key = key_of(line); kept(key) && !launch.contains(key)) {
                text += line + "\n";
            }
        }
    }
    for (const auto& [key, value] : launch) {
        text += key;
        text += " = \"";
        text += value;
        text += "\"\n";
    }
    text += std::string(kQuit) + " = \"2\"\n#include \"" + original + "\"\n";
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());
    if (ec || storage::write_file_atomic(file, bytes) != storage::AtomicWrite::ok) {
        return std::unexpected(ClientError{
            ClientErrc::disk, "nie udało się zapisać ustawień RetroArch: " + common::utf8_of(file)});
    }
    return {};
}

DeviceEmulators& device_emulators() {
    static DeviceEmulators emulators;
    return emulators;
}

}  // namespace es::cli::app
