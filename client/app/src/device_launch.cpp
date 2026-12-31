#include "es/cli/app/device_launch.hpp"

#include "es/cli/app/save_sync.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"
#include "es/storage/atomic_file.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <fstream>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace fs = std::filesystem;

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

namespace {

constexpr std::string_view kArmsx2SessionFile = "armsx2_session.txt";
constexpr std::string_view kArmsx2ParkFile = "armsx2_orig_Mcd001.ps2";

std::string lower_str(std::string s) {
    std::ranges::transform(
        s, s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

bool is_p2s_state(const fs::path& p) {
    const std::string name = lower_str(common::utf8_of(p.filename()));
    return name.ends_with(".p2s") && !name.ends_with(".p2s.backup");
}

// ArmSX2 numeruje sloty 00..09, a PCSX2 na PC pokazuje w menu sloty 01..10.
std::string shift_p2s_slot(const std::string& name, int delta, int min_slot, int max_slot) {
    if (!name.ends_with(".p2s") || name.size() < 8) {
        return name;
    }
    const std::size_t ext = name.size() - 4;
    if (ext < 3 || name[ext - 3] != '.') {
        return name;
    }
    int slot = 0;
    const auto [ptr, ec] = std::from_chars(name.data() + ext - 2, name.data() + ext, slot);
    if (ec != std::errc{} || ptr != name.data() + ext || slot < min_slot || slot > max_slot) {
        return name;
    }
    return std::format("{}.{:02d}.p2s", name.substr(0, ext - 3), slot + delta);
}

std::string to_armsx2_state_name(const std::string& name) {
    return shift_p2s_slot(name, -1, 1, 10);
}

std::string to_pcsx2_state_name(const std::string& name) {
    return shift_p2s_slot(name, +1, 0, 9);
}

std::optional<fs::path> find_card(const fs::path& memcards_dir) {
    std::error_code ec;
    for (fs::directory_iterator it(memcards_dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || common::is_link(it->path())) {
            continue;
        }
        if (lower_str(common::utf8_of(it->path().filename())) == "mcd001.ps2") {
            return it->path();
        }
    }
    return std::nullopt;
}

ClientResult<void> copy_atomic_file(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (ec) {
        return std::unexpected(ClientError{ClientErrc::disk, "katalog zapisów PS2: " + ec.message()});
    }
    fs::path tmp = to;
    tmp += ".tmp";
    fs::copy_file(from, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec || !flush_file(tmp) || !copy_mtime(from, tmp)) {
        fs::remove(tmp, ec);
        return std::unexpected(
            ClientError{ClientErrc::disk, "zapis pliku PS2: " + common::utf8_of(to.filename())});
    }
    fs::rename(tmp, to, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return std::unexpected(ClientError{ClientErrc::disk, "podmiana pliku PS2: " + ec.message()});
    }
    return {};
}

std::optional<std::string> dir_p2s_version(const fs::path& dir) {
    std::optional<std::string> best;
    std::uint64_t best_ticks = 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || common::is_link(it->path()) || !is_p2s_state(it->path())) {
            continue;
        }
        const auto stamp = common::file_stamp(it->path());
        if (!stamp || (best && stamp->ticks <= best_ticks)) {
            continue;
        }
        if (auto v = p2s_version(it->path())) {
            best = std::move(v);
            best_ticks = stamp->ticks;
        }
    }
    return best;
}

}  // namespace

std::optional<std::string> p2s_version(const fs::path& file) {
    const auto free_ar = [](struct archive* a) {
        if (a != nullptr) {
            archive_read_free(a);
        }
    };
    const std::unique_ptr<struct archive, decltype(free_ar)> ar(archive_read_new(), free_ar);
    if (!ar) {
        return std::nullopt;
    }
    archive_read_support_format_zip(ar.get());
#ifdef _WIN32
    if (archive_read_open_filename_w(ar.get(), file.c_str(), 16384) != ARCHIVE_OK) {
#else
    if (archive_read_open_filename(ar.get(), common::utf8_of(file).c_str(), 16384) != ARCHIVE_OK) {
#endif
        return std::nullopt;
    }
    struct archive_entry* entry = nullptr;
    while (archive_read_next_header(ar.get(), &entry) == ARCHIVE_OK) {
        const char* raw = archive_entry_pathname(entry);
        if (raw != nullptr && lower_str(raw) == "pcsx2 savestate version.id") {
            std::array<char, 4> buf{};
            const auto n = archive_read_data(ar.get(), buf.data(), buf.size());
            if (n == static_cast<la_ssize_t>(buf.size())) {
                return std::string(buf.data(), buf.size());
            }
            return std::nullopt;
        }
        archive_read_data_skip(ar.get());
    }
    return std::nullopt;
}

std::string p2s_prefix(std::string_view name) {
    if (!name.ends_with(".p2s")) {
        return {};
    }
    name.remove_suffix(4);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos) {
        const std::string_view tail = name.substr(dot + 1);
        const bool digits =
            !tail.empty() && std::ranges::all_of(tail, [](char c) { return c >= '0' && c <= '9'; });
        if (digits) {
            name = name.substr(0, dot);
        }
    }
    if (name.ends_with(".autosave")) {
        name.remove_suffix(9);
    } else if (name.ends_with(".resume")) {
        name.remove_suffix(7);
    }
    return std::string(name);
}

std::map<std::string, std::int64_t> snapshot_p2s_stamps(const fs::path& sstates_dir) {
    std::map<std::string, std::int64_t> out;
    std::error_code ec;
    for (fs::directory_iterator it(sstates_dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || common::is_link(it->path()) || !is_p2s_state(it->path())) {
            continue;
        }
        if (const auto stamp = common::file_stamp(it->path())) {
            out[common::utf8_of(it->path().filename())] = static_cast<std::int64_t>(stamp->ticks);
        }
    }
    return out;
}

ClientResult<void> leave_armsx2_saves(const fs::path& shared_root) {
    const fs::path session = shared_root / kArmsx2SessionFile;
    std::error_code ec;
    if (!fs::exists(session, ec) || ec) {
        return {};
    }
    std::ifstream in(session, std::ios::binary);
    std::string saves_utf8, ps2_utf8, card_name;
    if (!std::getline(in, saves_utf8) || !std::getline(in, ps2_utf8) || !std::getline(in, card_name) ||
        saves_utf8.empty() || ps2_utf8.empty() || card_name.empty()) {
        in.close();
        fs::remove(session, ec);
        return {};
    }
    in.close();
    const fs::path saves_dir = common::path_of(saves_utf8);
    const fs::path ps2_dir = common::path_of(ps2_utf8);
    const fs::path memcards = ps2_dir / "memcards";
    fs::path cur_card = memcards / common::path_of(card_name);
    if (!fs::exists(cur_card, ec) || ec) {
        if (const auto found = find_card(memcards)) {
            cur_card = *found;
        } else {
            cur_card.clear();
        }
    }
    if (!cur_card.empty() && fs::exists(cur_card, ec) && !ec) {
        if (auto r = copy_atomic_file(cur_card, saves_dir / "Mcd001.ps2"); !r) {
            return r;
        }
        fs::remove(cur_card, ec);
    }
    const fs::path park = shared_root / kArmsx2ParkFile;
    if (fs::exists(park, ec) && !ec) {
        if (auto r = copy_atomic_file(park, memcards / common::path_of(card_name)); !r) {
            return r;
        }
        fs::remove(park, ec);
    }
    fs::remove(session, ec);
    return {};
}

ClientResult<void> begin_armsx2_saves(const fs::path& shared_root, const fs::path& ps2_dir,
                                      const fs::path& saves_dir, const std::string& chosen_state) {
    if (auto r = leave_armsx2_saves(shared_root); !r) {
        return r;
    }
    const fs::path memcards = ps2_dir / "memcards";
    const auto device_card = find_card(memcards);
    const std::string card_name = device_card ? common::utf8_of(device_card->filename()) : "mcd001.ps2";
    const fs::path save_card = saves_dir / "Mcd001.ps2";
    std::error_code ec;
    // Każda gra ma własną kartę pamięci: bez karty na serwerze odkładamy kartę urządzenia,
    // żeby ArmSX2 założył nową pustą kartę wyłącznie dla tej gry.
    const fs::path park = shared_root / kArmsx2ParkFile;
    if (device_card) {
        if (!fs::exists(park, ec) && !ec) {
            if (auto r = copy_atomic_file(*device_card, park); !r) {
                return r;
            }
        }
        fs::remove(*device_card, ec);
    }
    const std::string meta =
        common::utf8_of(saves_dir) + "\n" + common::utf8_of(ps2_dir) + "\n" + card_name + "\n";
    const std::vector<std::uint8_t> bytes(meta.begin(), meta.end());
    if (storage::write_file_atomic(shared_root / kArmsx2SessionFile, bytes) != storage::AtomicWrite::ok) {
        return std::unexpected(ClientError{ClientErrc::disk, "zapis sesji ArmSX2"});
    }
    if (fs::exists(save_card, ec) && !ec) {
        if (auto r = copy_atomic_file(save_card, memcards / common::path_of(card_name)); !r) {
            return r;
        }
    }
    const fs::path sstates = ps2_dir / "sstates";
    const fs::path saves_states = saves_dir / "states";
    const auto device_ver = dir_p2s_version(sstates);
    for (fs::directory_iterator it(saves_states, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || common::is_link(it->path()) || !is_p2s_state(it->path())) {
            continue;
        }
        if (device_ver) {
            const auto ver = p2s_version(it->path());
            if (!ver || *ver != *device_ver) {
                continue;
            }
        }
        const std::string dst_name = to_armsx2_state_name(common::utf8_of(it->path().filename()));
        const fs::path dst = sstates / common::path_of(dst_name);
        const auto src_stamp = common::file_stamp(it->path());
        const auto dst_stamp = common::file_stamp(dst);
        if (!dst_stamp || (src_stamp && src_stamp->ticks > dst_stamp->ticks)) {
            if (auto r = copy_atomic_file(it->path(), dst); !r) {
                return r;
            }
        }
    }
    if (!chosen_state.empty()) {
        const fs::path src = saves_states / common::path_of(chosen_state);
        if (const std::string prefix = p2s_prefix(chosen_state);
            !prefix.empty() && fs::exists(src, ec) && !ec &&
            (!device_ver || p2s_version(src) == device_ver)) {
            if (auto r = copy_atomic_file(src, sstates / common::path_of(prefix + ".autosave.p2s")); !r) {
                return r;
            }
        }
    }
    return {};
}

ClientResult<void> collect_armsx2_states(const fs::path& ps2_dir, const fs::path& saves_states_dir,
                                         const std::map<std::string, std::int64_t>& before_stamps) {
    const fs::path sstates = ps2_dir / "sstates";
    std::error_code ec;
    for (fs::directory_iterator it(sstates, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || common::is_link(it->path()) || !is_p2s_state(it->path())) {
            continue;
        }
        const std::string name = common::utf8_of(it->path().filename());
        const auto stamp = common::file_stamp(it->path());
        if (!stamp) {
            continue;
        }
        const auto prev = before_stamps.find(name);
        if (prev != before_stamps.end() && static_cast<std::int64_t>(stamp->ticks) <= prev->second) {
            continue;
        }
        const std::string dst_name = to_pcsx2_state_name(name);
        if (auto r = copy_atomic_file(it->path(), saves_states_dir / common::path_of(dst_name)); !r) {
            return r;
        }
    }
    return {};
}

}  // namespace es::cli::app
