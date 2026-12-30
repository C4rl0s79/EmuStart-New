#include "es/cli/app/device_launch.hpp"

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

}  // namespace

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
    if (out.core == "mupen64plus_next") {
        out.core = "mupen64plus_next_gles3";  // tak nazywa się na Androidzie
    }
    return out;
}

ClientResult<void> write_player_config(const std::filesystem::path& file, const std::string& original) {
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
            if (const std::string key = key_of(line); kept(key)) {
                text += line + "\n";
            }
        }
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
