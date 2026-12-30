#include "es/cli/app/emu_input.hpp"

#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/save_states.hpp"
#include "es/cli/infra/game_window.hpp"

#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
// Te same bity co w XInput: maska przycisków jest wspólna dla wszystkich systemów.
constexpr std::uint16_t XINPUT_GAMEPAD_DPAD_UP = 0x0001;
constexpr std::uint16_t XINPUT_GAMEPAD_DPAD_DOWN = 0x0002;
constexpr std::uint16_t XINPUT_GAMEPAD_BACK = 0x0020;
constexpr std::uint16_t XINPUT_GAMEPAD_LEFT_THUMB = 0x0040;
constexpr std::uint16_t XINPUT_GAMEPAD_RIGHT_THUMB = 0x0080;
constexpr std::uint16_t XINPUT_GAMEPAD_RIGHT_SHOULDER = 0x0200;
constexpr std::uint16_t XINPUT_GAMEPAD_A = 0x1000;
constexpr std::uint16_t XINPUT_GAMEPAD_B = 0x2000;
constexpr std::uint16_t XINPUT_GAMEPAD_X = 0x4000;
constexpr std::uint16_t XINPUT_GAMEPAD_Y = 0x8000;
#endif

namespace es::cli::app {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

using Pair = std::pair<std::string_view, std::string_view>;

// PCSX2 i DuckStation: te same nazwy przycisków pada i źródła XInput; SDL: `pad_binding`.
constexpr std::array<Pair, 26> kPadButtons{{{"Up", "DPadUp"},
                                            {"Down", "DPadDown"},
                                            {"Left", "DPadLeft"},
                                            {"Right", "DPadRight"},
                                            {"Triangle", "Y"},
                                            {"Circle", "B"},
                                            {"Cross", "A"},
                                            {"Square", "X"},
                                            {"Select", "Back"},
                                            {"Start", "Start"},
                                            {"L1", "LeftShoulder"},
                                            {"R1", "RightShoulder"},
                                            {"L2", "+LeftTrigger"},
                                            {"R2", "+RightTrigger"},
                                            {"L3", "LeftStick"},
                                            {"R3", "RightStick"},
                                            {"LUp", "-LeftY"},
                                            {"LDown", "+LeftY"},
                                            {"LLeft", "-LeftX"},
                                            {"LRight", "+LeftX"},
                                            {"RUp", "-RightY"},
                                            {"RDown", "+RightY"},
                                            {"RLeft", "-RightX"},
                                            {"RRight", "+RightX"},
                                            {"LargeMotor", "LargeMotor"},
                                            {"SmallMotor", "SmallMotor"}}};

// Domyślne skróty emulatorów i te, których potrzebuje Select + przycisk.
constexpr std::array<Pair, 10> kPcsx2Hotkeys{{{"OpenPauseMenu", "Keyboard/Escape"},
                                              {"TogglePause", "Keyboard/Space"},
                                              {"ToggleFullscreen", "Keyboard/Alt & Keyboard/Return"},
                                              {"ToggleTurbo", "Keyboard/Tab"},
                                              {"SaveStateToSlot", "Keyboard/F1"},
                                              {"NextSaveStateSlot", "Keyboard/F2"},
                                              {"PreviousSaveStateSlot", "Keyboard/Shift & Keyboard/F2"},
                                              {"LoadStateFromSlot", "Keyboard/F3"},
                                              {"Screenshot", "Keyboard/F8"},
                                              {"ToggleVideoCapture", "Keyboard/Control & Keyboard/F12"}}};
constexpr std::array<Pair, 11> kDuckHotkeys{{{"OpenPauseMenu", "Keyboard/Escape"},
                                             {"TogglePause", "Keyboard/Space"},
                                             {"ToggleFullscreen", "Keyboard/F11"},
                                             {"FastForward", "Keyboard/Tab"},
                                             {"ToggleFastForward", "Keyboard/Control & Keyboard/F11"},
                                             {"LoadSelectedSaveState", "Keyboard/F1"},
                                             {"SaveSelectedSaveState", "Keyboard/F2"},
                                             {"SelectPreviousSaveStateSlot", "Keyboard/F3"},
                                             {"SelectNextSaveStateSlot", "Keyboard/F4"},
                                             {"Screenshot", "Keyboard/F10"},
                                             {"ToggleMediaCapture", "Keyboard/Control & Keyboard/F12"}}};

// Skróty Dolphina, które naciska EmuStart (EmustartNXT `Dolphin._HK`).
constexpr std::array<Pair, 7> kDolphinHotkeys{
    {{"Other State Hotkeys/Increase Selected State Slot", "CTRL+F11"},
     {"Other State Hotkeys/Decrease Selected State Slot", "CTRL+F10"},
     {"Save State/Save to Selected Slot", "CTRL+F12"},
     {"Load State/Load from Selected Slot", "CTRL+F9"},
     {"General/Toggle Pause", "F10"},
     {"General/Take Screenshot", "F9"},
     {"Emulation Speed/Disable Emulation Speed Limit", "TAB"}}};

// Profil pada GameCube z paczki Dolphina (`Sys/Profiles/GCPad`), ten sam dla XInput i SDL; `Device` osobno.
constexpr std::array<Pair, 25> kDolphinPad{{{"Buttons/A", "`Button A`"},
                                            {"Buttons/B", "`Button B`"},
                                            {"Buttons/X", "`Button X`"},
                                            {"Buttons/Y", "`Button Y`"},
                                            {"Buttons/Z", "`Shoulder R`"},
                                            {"Buttons/Start", "`Start`"},
                                            {"Main Stick/Up", "`Left Y+`"},
                                            {"Main Stick/Down", "`Left Y-`"},
                                            {"Main Stick/Left", "`Left X-`"},
                                            {"Main Stick/Right", "`Left X+`"},
                                            {"C-Stick/Up", "`Right Y+`"},
                                            {"C-Stick/Down", "`Right Y-`"},
                                            {"C-Stick/Left", "`Right X-`"},
                                            {"C-Stick/Right", "`Right X+`"},
                                            {"Triggers/L", "`Trigger L`"},
                                            {"Triggers/R", "`Trigger R`"},
                                            {"Triggers/L-Analog", "`Trigger L`"},
                                            {"Triggers/R-Analog", "`Trigger R`"},
                                            {"D-Pad/Up", "`Pad N`"},
                                            {"D-Pad/Down", "`Pad S`"},
                                            {"D-Pad/Left", "`Pad W`"},
                                            {"D-Pad/Right", "`Pad E`"},
                                            {"Rumble/Motor", "`Motor L` | `Motor R`"},
                                            {"Main Stick/Calibration", "100.00"},
                                            {"C-Stick/Calibration", "100.00"}}};

// Pilot Wii z Nunchukiem na padzie. Prawa gałka przesuwa wskaźnik, a po puszczeniu zostawia go w miejscu:
// inaczej nie dałoby się wskazać przycisku i nacisnąć A tym samym kciukiem.
constexpr std::array<Pair, 32> kDolphinWiimote{{{"Buttons/A", "`Button A`"},
                                                {"Buttons/B", "`Button B` | `Trigger R`"},
                                                {"Buttons/1", "`Button X`"},
                                                {"Buttons/2", "`Button Y`"},
                                                {"Buttons/-", "`Back`"},
                                                {"Buttons/+", "`Start`"},
                                                {"Buttons/Home", "`Thumb L`"},
                                                {"D-Pad/Up", "`Pad N`"},
                                                {"D-Pad/Down", "`Pad S`"},
                                                {"D-Pad/Left", "`Pad W`"},
                                                {"D-Pad/Right", "`Pad E`"},
                                                {"IR/Up", "`Right Y+`"},
                                                {"IR/Down", "`Right Y-`"},
                                                {"IR/Left", "`Right X-`"},
                                                {"IR/Right", "`Right X+`"},
                                                {"IR/Recenter", "`Thumb R`"},
                                                {"IR/Relative Input", "True"},
                                                {"Shake/X", "`Shoulder R`"},
                                                {"Shake/Y", "`Shoulder R`"},
                                                {"Shake/Z", "`Shoulder R`"},
                                                {"Extension", "Nunchuk"},
                                                {"Nunchuk/Buttons/C", "`Shoulder L`"},
                                                {"Nunchuk/Buttons/Z", "`Trigger L`"},
                                                {"Nunchuk/Stick/Up", "`Left Y+`"},
                                                {"Nunchuk/Stick/Down", "`Left Y-`"},
                                                {"Nunchuk/Stick/Left", "`Left X-`"},
                                                {"Nunchuk/Stick/Right", "`Left X+`"},
                                                {"Nunchuk/Stick/Calibration", "100.00"},
                                                {"Nunchuk/Shake/X", "`Shoulder R`"},
                                                {"Nunchuk/Shake/Y", "`Shoulder R`"},
                                                {"Nunchuk/Shake/Z", "`Shoulder R`"},
                                                {"Rumble/Motor", "`Motor L` | `Motor R`"}}};

// Przypisania, które Dolphin wpisuje sam; zmiana choć jednego oznacza sterowanie ustawione przez gracza.
constexpr std::array<Pair, 17> kDolphinMouseWiimote{{{"Buttons/A", "`Click 0`"},
                                                     {"Buttons/B", "`Click 1`"},
                                                     {"Buttons/1", "`1`"},
                                                     {"Buttons/2", "`2`"},
                                                     {"Buttons/-", "Q"},
                                                     {"Buttons/+", "E"},
                                                     {"D-Pad/Up", "UP"},
                                                     {"D-Pad/Down", "DOWN"},
                                                     {"D-Pad/Left", "LEFT"},
                                                     {"D-Pad/Right", "RIGHT"},
                                                     {"IR/Up", "`Cursor Y-`"},
                                                     {"Extension", "Nunchuk"},
                                                     {"Nunchuk/Buttons/C", "LCONTROL"},
                                                     {"Nunchuk/Buttons/Z", "LSHIFT"},
                                                     {"Nunchuk/Stick/Up", "W"},
                                                     {"Nunchuk/Stick/Left", "A"},
                                                     {"Shake/X", "`Click 2`"}}};

constexpr std::string_view kDolphinKeyboard = "DInput/0/Keyboard Mouse";

std::string upper(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

std::string_view trim(std::string_view s) {
    const auto a = s.find_first_not_of(" \t`");
    return a == std::string_view::npos ? std::string_view() : s.substr(a, s.find_last_not_of(" \t`") - a + 1);
}

std::vector<std::string_view> split(std::string_view s, char by) {
    std::vector<std::string_view> out;
    for (std::size_t at = 0; at <= s.size();) {
        const std::size_t end = std::min(s.find(by, at), s.size());
        if (const auto part = trim(s.substr(at, end - at)); !part.empty()) {
            out.push_back(part);
        }
        at = end + 1;
    }
    return out;
}

// Nazwa klawisza z ustawień emulatora → nazwa dla `send_keys`; pusta = nie da się nacisnąć.
std::string key_name(std::string_view raw) {
    std::string name = upper(raw);
    if (name.ends_with("CONTROL")) {
        name = "CTRL";
    } else if (name == "RETURN") {
        name = "ENTER";
    } else if (name == "LSHIFT" || name == "RSHIFT") {
        name = "SHIFT";
    } else if (name == "MENU" || name == "LMENU" || name == "RMENU") {
        name = "ALT";
    }
    return infra::known_key(name) ? name : std::string();
}

// `Keyboard/Shift & Keyboard/F2` (PCSX2, DuckStation) → `SHIFT+F2`; przypisanie spoza klawiatury = puste.
std::string qt_keys(std::string_view binding) {
    std::string out;
    for (std::string_view part : split(binding, '&')) {
        if (!part.starts_with("Keyboard/")) {
            return {};
        }
        const std::string name = key_name(part.substr(9));
        if (name.empty()) {
            return {};
        }
        out += (out.empty() ? "" : "+") + name;
    }
    return out;
}

// Jedna alternatywa Dolphina, np. @(`DInput/0/Keyboard Mouse:Ctrl`+`F11`) → (urządzenie albo "", nazwa).
std::vector<std::pair<std::string, std::string>> dolphin_tokens(std::string_view alt) {
    if (alt.starts_with("@(") && alt.ends_with(')')) {
        alt = alt.substr(2, alt.size() - 3);
    }
    std::vector<std::pair<std::string, std::string>> out;
    for (const std::string_view token : split(alt, '+')) {
        const auto colon = token.rfind(':');
        out.emplace_back(colon == std::string_view::npos ? "" : token.substr(0, colon),
                         colon == std::string_view::npos ? token : token.substr(colon + 1));
    }
    return out;
}

// `on_keyboard`: urządzeniem skrótów w pliku jest klawiatura, więc nazwa bez urządzenia to klawisz.
std::string dolphin_keys(std::string_view alt, bool on_keyboard) {
    std::string out;
    for (const auto& [device, name] : dolphin_tokens(alt)) {
        const bool keyboard = device.empty() ? on_keyboard : upper(device).contains("KEYBOARD");
        const std::string key = keyboard ? key_name(name) : std::string();
        if (key.empty()) {
            return {};
        }
        out += (out.empty() ? "" : "+") + key;
    }
    return out;
}

// Skrót Dolphina na samym Select albo na Select z przyciskiem, który należy do EmuStart.
bool dolphin_conflict(std::string_view alt) {
    static const std::set<std::string, std::less<>> kOurs{"BUTTON A", "BUTTON X",   "BUTTON Y", "BUTTON S",
                                                          "BUTTON W", "BUTTON N",   "PAD N",    "PAD S",
                                                          "THUMB L",  "SHOULDER R", "THUMB R"};
    const auto tokens = dolphin_tokens(alt);
    const bool select = std::ranges::any_of(tokens, [](const auto& t) { return upper(t.second) == "BACK"; });
    return select && (tokens.size() == 1 || std::ranges::any_of(tokens, [](const auto& t) {
                          return kOurs.contains(upper(t.second));
                      }));
}

std::string dolphin_expression(std::string_view keys, std::string_view device) {
    std::string out;
    std::size_t count = 0;
    for (const std::string_view key : split(keys, '+')) {
        const std::string_view name = key == "CTRL"    ? "Ctrl"
                                      : key == "SHIFT" ? "Shift"
                                      : key == "ALT"   ? "Alt"
                                      : key == "ENTER" ? "RETURN"
                                                       : key;
        out += (count++ == 0 ? "`" : "+`") + std::string(device) + ":" + std::string(name) + "`";
    }
    return count > 1 ? "@(" + out + ")" : out;
}

bool dolphin_on_keyboard(const std::map<std::string, std::string>& section) {
    const auto it = section.find("Device");
    return it == section.end() || it->second.empty() || upper(it->second).contains("KEYBOARD");
}

std::string joined(const std::vector<std::string>& alternatives) {
    std::string out;
    for (const std::string& a : alternatives) {
        out += (out.empty() ? "" : " | ") + a;
    }
    return out;
}

// `split` zdejmuje znaki `, więc alternatywy Dolphina dzielone osobno.
std::vector<std::string> dolphin_alternatives(std::string_view raw) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at <= raw.size();) {
        const std::size_t end = std::min(raw.find('|', at), raw.size());
        const std::string_view part = raw.substr(at, end - at);
        if (const auto a = part.find_first_not_of(" \t"); a != std::string_view::npos) {
            out.emplace_back(part.substr(a, part.find_last_not_of(" \t") - a + 1));
        }
        at = end + 1;
    }
    return out;
}

// Pady graczy, które emulator dostanie: najwyżej `seats`. `slot` pada SDL = jego numer w emulatorze.
// shortcut: z padów SDL tylko model pierwszego z nich, bo numerów różnych modeli nie znamy przed startem;
// zmienić po odczycie numerów biblioteką SDL emulatora (EmustartNXT `sdlpads.py`).
std::vector<infra::GamePad> emu_pads(const std::vector<infra::GamePad>& pads, std::size_t seats) {
    std::vector<infra::GamePad> out;
    int sdl = 0;
    const auto first = std::ranges::find(pads, false, &infra::GamePad::xinput);
    for (infra::GamePad p : pads) {
        if (out.size() == seats) {
            break;
        }
        if (!p.xinput) {
            if (p.vendor != first->vendor || p.product != first->product) {
                continue;
            }
            p.slot = sdl++;
        }
        out.push_back(std::move(p));
    }
    if (out.empty()) {
        out.emplace_back();  // żaden pad nie jest podłączony: miejsce 0 XInput, pad włączony później zadziała
    }
    return out;
}

constexpr std::size_t kQtSeats = 2;
constexpr std::size_t kDolphinSeats = 4;

std::string dolphin_device(const infra::GamePad& pad) {
    return (pad.xinput ? "XInput/" : "SDL/") + std::to_string(pad.slot) + "/" +
           (pad.xinput ? "Gamepad" : pad.name);
}

// Pady jednej konsoli: plik z przypisaniami, sekcja gracza i miejsce, w którym Dolphin włącza jego gniazdo.
struct DolphinPads {
    const char* file;
    std::string_view section;
    std::span<const Pair> profile;
    const char* port_file;
    std::string_view port;
    std::string_view plugged;
};

std::expected<void, std::string> prepare_dolphin_pads(const fs::path& config, const DolphinPads& pads,
                                                      const std::vector<infra::GamePad>& players) {
    const fs::path file = config / pads.file;
    IniValues values;
    IniValues ports;
    for (std::size_t n = 0; n < kDolphinSeats; ++n) {
        const std::string name = std::format("{}{}", pads.section, n + 1);
        const auto bound = read_ini_section(file, name);
        const auto get = [&](std::string_view key) {
            const auto it = bound.find(std::string(key));
            return it == bound.end() ? std::string() : it->second;
        };
        const std::string device = get("Device");
        // Pilot Wii, którego Dolphin sam ustawił na klawiaturę i mysz przy pierwszym uruchomieniu.
        const bool untouched = device == kDolphinKeyboard &&
                               std::ranges::all_of(kDolphinMouseWiimote,
                                                   [&](const Pair& p) { return get(p.first) == p.second; });
        const bool free = device.empty() || get("Buttons/A").empty() || untouched;
        const bool profile =
            std::ranges::all_of(pads.profile, [&](const Pair& p) { return get(p.first) == p.second; });
        const bool ours = profile && (device.starts_with("XInput/") || device.starts_with("SDL/"));
        const bool released = profile && device.empty();  // poprzednia gra ruszyła bez tego pada
        const std::string source = get("Source");
        const bool real = !source.empty() && source != "0" && source != "1";  // prawdziwy pilot Wii
        if (real || (n == 0 && !bound.empty() && !ours && !released && !untouched)) {
            return {};  // własne sterowanie gracza
        }
        const std::string port = pads.port.empty() ? name + "|Source" : std::format("{}{}", pads.port, n);
        if (n < players.size() && (free || (ours && device != dolphin_device(players[n])))) {
            values[name + "|Device"] = dolphin_device(players[n]);
            for (const auto& [key, value] : pads.profile) {
                values[std::format("{}|{}", name, key)] = std::string(value);
            }
            ports[port] = std::string(pads.plugged);
        } else if (n >= players.size() && ours) {
            values[name + "|Device"] = "";
            ports[port] = "0";
        }
    }
    if (values.empty()) {
        return {};
    }
    if (auto r = write_ini_values(file, values); !r) {
        return r;
    }
    return write_ini_values(config / pads.port_file, ports);
}

std::expected<void, std::string> prepare_dolphin(const fs::path& emu_dir,
                                                 const std::vector<infra::GamePad>& players) {
    const fs::path config = emu_dir / "User" / "Config";
    std::error_code ec;
    fs::create_directories(config, ec);
    for (const DolphinPads& pads :
         {DolphinPads{"GCPadNew.ini", "GCPad", kDolphinPad, "Dolphin.ini", "Core|SIDevice", "6"},
          DolphinPads{"WiimoteNew.ini", "Wiimote", kDolphinWiimote, "WiimoteNew.ini", "", "1"}}) {
        if (auto r = prepare_dolphin_pads(config, pads, players); !r) {
            return r;
        }
    }

    const fs::path file = config / "Hotkeys.ini";
    const auto section = read_ini_section(file, "Hotkeys");
    const bool on_keyboard = dolphin_on_keyboard(section);
    const auto device = section.find("Device");
    const std::string target = on_keyboard && device != section.end() && !device->second.empty()
                                   ? device->second
                                   : std::string(kDolphinKeyboard);
    IniValues changes;
    if (section.empty()) {  // nowy plik: Dolphin nie dopisze już swoich domyślnych
        changes["Hotkeys|Device"] = target;
        changes["Hotkeys|General/Stop"] = dolphin_expression("ESCAPE", target);
        changes["Hotkeys|General/Toggle Fullscreen"] = dolphin_expression("ALT+ENTER", target);
    }
    std::map<std::string, std::set<std::string>> used;  // klawisze → skróty, które już je mają
    std::map<std::string, std::vector<std::string>> kept;
    for (const auto& [name, raw] : section) {
        if (name == "Device") {
            continue;
        }
        const auto all = dolphin_alternatives(raw);
        auto& keep = kept[name];
        std::ranges::copy_if(all, std::back_inserter(keep),
                             [](const std::string& a) { return !dolphin_conflict(a); });
        if (keep.size() != all.size()) {
            changes["Hotkeys|" + name] = joined(keep);
        }
        for (const std::string& a : keep) {
            if (const std::string keys = dolphin_keys(a, on_keyboard); !keys.empty()) {
                used[keys].insert(name);
            }
        }
    }
    for (const auto& [name_view, fallback] : kDolphinHotkeys) {
        const std::string name(name_view);
        auto& mine = kept[name];
        if (std::ranges::any_of(
                mine, [&](const std::string& a) { return !dolphin_keys(a, on_keyboard).empty(); })) {
            continue;
        }
        const auto taken = used.find(std::string(fallback));
        if (taken != used.end() && !taken->second.empty()) {
            continue;  // klawisz robi już w Dolphinie coś innego
        }
        mine.push_back(dolphin_expression(fallback, target));
        changes["Hotkeys|" + name] = joined(mine);
    }
    return changes.empty() ? std::expected<void, std::string>{} : write_ini_values(file, changes);
}

fs::path qt_ini(std::string_view family, const fs::path& emu_dir) {
    return family == "pcsx2" ? emu_dir / "inis" / "PCSX2.ini" : emu_dir / "settings.ini";
}

// Przycisk pada w ustawieniach PCSX2 i DuckStation.
std::string pad_binding(std::string_view family, bool xinput, int slot, std::string_view button) {
    static constexpr std::array<Pair, 4> kPcsx2Sdl{
        {{"A", "FaceSouth"}, {"B", "FaceEast"}, {"X", "FaceWest"}, {"Y", "FaceNorth"}}};
    if (!xinput && family == "pcsx2") {
        if (const auto it = std::ranges::find(kPcsx2Sdl, button, &Pair::first); it != kPcsx2Sdl.end()) {
            button = it->second;
        }
    }
    return (xinput ? "XInput-" : "SDL-") + std::to_string(slot) + "/" + std::string(button);
}

// Pad w całości albo wcale: gracz, który przypisał choć jeden przycisk, ma swoje sterowanie.
void prepare_qt_pads(std::string_view family, const fs::path& file,
                     const std::vector<infra::GamePad>& players, IniValues& changes) {
    bool changed = false;
    bool own = false;
    for (std::size_t n = 0; n < kQtSeats; ++n) {
        const std::string name = "Pad" + std::to_string(n + 1);
        const auto pad = read_ini_section(file, name);
        const auto written_for = [&](bool xinput, int slot) {
            return std::ranges::all_of(kPadButtons, [&](const Pair& p) {
                const auto it = pad.find(std::string(p.first));
                return it != pad.end() && it->second == pad_binding(family, xinput, slot, p.second);
            });
        };
        const bool free = std::ranges::all_of(kPadButtons, [&](const Pair& p) {
            const auto it = pad.find(std::string(p.first));
            return it == pad.end() || it->second.empty();
        });
        bool ours = false;
        for (int slot = 0; slot < 4 && !free && !ours; ++slot) {
            ours = written_for(true, slot) || written_for(false, slot);
        }
        if (!free && !ours) {
            if (n == 0) {
                return;  // własne sterowanie gracza 1
            }
            own = true;
        } else if (n < players.size() && !written_for(players[n].xinput, players[n].slot)) {
            changed = true;
            changes[name + "|Type"] = family == "pcsx2" ? "DualShock2" : "AnalogController";
            for (const auto& [key, value] : kPadButtons) {
                changes[name + "|" + std::string(key)] =
                    pad_binding(family, players[n].xinput, players[n].slot, value);
            }
        } else if (n >= players.size() && ours) {
            changed = true;  // odpięty, żeby jeden pad nie sterował dwoma graczami
            changes[name + "|Type"] = "None";
            for (const auto& [key, value] : kPadButtons) {
                changes[name + "|" + std::string(key)] = "";
            }
        }
    }
    // Tylko potrzebne źródła: przez oba naraz ten sam pad byłby w emulatorze dwa razy.
    for (const bool xinput : {true, false}) {
        const bool needed = std::ranges::find(players, xinput, &infra::GamePad::xinput) != players.end();
        if (changed && (needed || !own)) {
            changes[xinput ? "InputSources|XInput" : "InputSources|SDL"] = needed ? "true" : "false";
        }
    }
}

std::expected<void, std::string> prepare_qt(std::string_view family, const fs::path& emu_dir,
                                            const std::vector<infra::GamePad>& players) {
    const fs::path file = qt_ini(family, emu_dir);
    const auto empty_in = [](const std::map<std::string, std::string>& section, std::string_view key) {
        const auto it = section.find(std::string(key));
        return it == section.end() || it->second.empty();
    };
    IniValues changes;
    const auto hotkeys = read_ini_section(file, "Hotkeys");
    for (const auto& [key, value] :
         family == "pcsx2" ? std::span<const Pair>(kPcsx2Hotkeys) : std::span<const Pair>(kDuckHotkeys)) {
        if (empty_in(hotkeys, key)) {
            changes["Hotkeys|" + std::string(key)] = std::string(value);
        }
    }
    prepare_qt_pads(family, file, players, changes);
    return changes.empty() ? std::expected<void, std::string>{} : write_ini_values(file, changes);
}

fs::path ppsspp_controls(const fs::path& emu_dir) {
    return emu_dir / "memstick" / "PSP" / "SYSTEM" / "controls.ini";
}

// `1-113:1-140` (urządzenie-kod klawisza Androida; kilka naraz przez „:”, alternatywy przez „,”).
std::string ppsspp_keys(std::string_view raw) {
    static const std::map<int, std::string_view> kNames{{61, "TAB"},   {68, "GRAVE"}, {111, "ESCAPE"},
                                                        {113, "CTRL"}, {114, "CTRL"}, {59, "SHIFT"},
                                                        {60, "SHIFT"}};
    for (const std::string_view alternative : split(raw, ',')) {
        std::string out;
        bool ok = true;
        for (const std::string_view one : split(alternative, ':')) {
            int code = 0;
            ok = ok && one.starts_with("1-") && one.size() > 2 && one.size() <= 6;
            for (const char c : ok ? one.substr(2) : std::string_view()) {
                ok = ok && c >= '0' && c <= '9';
                code = code * 10 + (c - '0');
            }
            const auto named = kNames.find(code);
            const std::string name = code >= 131 && code <= 142 ? "F" + std::to_string(code - 130)
                                     : named != kNames.end()    ? std::string(named->second)
                                                                : std::string();
            ok = ok && !name.empty();
            out += (out.empty() ? "" : "+") + name;
        }
        if (ok && !out.empty()) {
            return out;
        }
    }
    return {};
}

// Home pierwszego pada XInput: urządzenie 20–23 = pad, 3 = NKCODE_HOME.
constexpr std::string_view kPpssppHome = "20-3";

bool binds(std::string_view raw, std::string_view key) {
    return std::ranges::contains(split(raw, ','), key);
}

std::expected<void, std::string> prepare_ppsspp(const fs::path& emu_dir) {
    const fs::path file = ppsspp_controls(emu_dir);
    const auto section = read_ini_section(file, "ControlMapping");
    if (section.empty()) {
        return {};  // plik z samymi naszymi klawiszami zabrałby domyślne sterowanie
    }
    // Ctrl + F10 / F11 / F12.
    static constexpr std::array<Pair, 3> kWanted{{{"Previous Slot", "1-113:1-140"},
                                                  {"Audio/Video Recording", "1-113:1-141"},
                                                  {"Screenshot", "1-113:1-142"}}};
    IniValues changes;
    for (const auto& [key, value] : kWanted) {
        const auto it = section.find(std::string(key));
        if (it == section.end() || it->second.empty()) {
            changes["ControlMapping|" + std::string(key)] = std::string(value);
        }
    }
    // Domyślnie pauzę otwiera Home tylko pierwszego pada XInput.
    if (const auto it = section.find("Pause"); it != section.end() && binds(it->second, kPpssppHome)) {
        std::string pause = it->second;
        for (const std::string_view home : {"21-3", "22-3", "23-3"}) {
            if (!binds(pause, home)) {
                pause += "," + std::string(home);
            }
        }
        if (pause != it->second) {
            changes["ControlMapping|Pause"] = pause;
        }
    }
    return changes.empty() ? std::expected<void, std::string>{} : write_ini_values(file, changes);
}

}  // namespace

namespace {

// Klawiatura Flycasta: jego domyślne przyciski i dopisane zapisy stanu (F1…F4) oraz pauza (F8).
constexpr std::string_view kFlycastKeyboard =
    "[digital]\nbind0 = 27:btn_a\nbind1 = 6:btn_b\nbind2 = 22:btn_x\nbind3 = 7:btn_y\n"
    "bind4 = 82:btn_dpad1_up\nbind5 = 81:btn_dpad1_down\nbind6 = 80:btn_dpad1_left\n"
    "bind7 = 79:btn_dpad1_right\nbind8 = 40:btn_start\nbind9 = 9:btn_trigger_left\n"
    "bind10 = 25:btn_trigger_right\nbind11 = 43:btn_menu\nbind12 = 44:btn_fforward\n"
    "bind13 = 12:btn_analog_up\nbind14 = 14:btn_analog_down\nbind15 = 13:btn_analog_left\n"
    "bind16 = 15:btn_analog_right\nbind17 = 4:btn_d\nbind18 = 69:btn_screenshot\n"
    "bind19 = 58:btn_prev_slot\nbind20 = 59:btn_quick_save\nbind21 = 60:btn_next_slot\n"
    "bind22 = 61:btn_jump_state\nbind23 = 65:btn_pause\n\n"
    "[emulator]\nmapping_name = Keyboard\nversion = 4\n";

std::expected<void, std::string> prepare_flycast(const fs::path& emu_dir) {
    const fs::path dir = emu_dir / "mappings";
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (const char* name : {"SDL_Keyboard.cfg", "SDL_Keyboard_arcade.cfg"}) {
        if (fs::exists(dir / name, ec)) {
            continue;  // klawisze gracza
        }
        std::ofstream f(dir / name, std::ios::binary);
        if (!(f << kFlycastKeyboard).flush()) {
            return std::unexpected("klawiatura Flycasta: nie da się zapisać pliku");
        }
    }
    return {};
}

}  // namespace

std::expected<void, std::string> prepare_emu_input(std::string_view family, const fs::path& emu_dir,
                                                   const std::vector<infra::GamePad>& pads) {
    if (family == "pcsx2" || family == "duckstation") {
        return prepare_qt(family, emu_dir, emu_pads(pads, kQtSeats));
    }
    if (family == "dolphin") {
        return prepare_dolphin(emu_dir, emu_pads(pads, kDolphinSeats));
    }
    if (family == "ppsspp") {
        return prepare_ppsspp(emu_dir);
    }
    if (family == "flycast") {
        return prepare_flycast(emu_dir);
    }
    return {};
}

infra::EnvVars pad_environment(std::string_view family, const std::vector<infra::GamePad>& pads) {
    const bool dolphin = family == "dolphin";
    if (!dolphin && family != "pcsx2" && family != "duckstation") {
        return {};
    }
    const auto players = emu_pads(pads, dolphin ? kDolphinSeats : kQtSeats);
    const auto sdl = std::ranges::find(players, false, &infra::GamePad::xinput);
    if (sdl == players.end()) {
        return {};
    }
    return {{L"SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT",
             std::format(L"0x{:04x}/0x{:04x}", sdl->vendor, sdl->product)}};
}

std::map<std::string, std::string> retroarch_pads(const fs::path& emu_dir,
                                                  const std::vector<infra::GamePad>& pads,
                                                  const infra::GameControllers& controllers,
                                                  const std::map<std::string, std::string>& policy) {
    std::map<std::string, std::string> out;
    if (pads.empty()) {
        return out;
    }
    // Port = miejsce na liście DirectInput (sterownik „xinput” RetroArcha 1.22, port `ra_ports` z
    // EmustartNXT). Wpis modelu z interfejsem XInput bierze kolejne zajęte miejsce XInput; nadmiarowe wpisy
    // odbiornika to porty bez pada (-1). Bez żadnego pada XInput działa sterownik „dinput”: każdy wpis to
    // pad.
    struct Port {
        int slot = -1;
        infra::ModelId model;
    };
    std::array<bool, 5> connected{};
    for (const infra::GamePad& p : pads) {
        if (p.xinput) {
            connected.at(static_cast<std::size_t>(p.slot)) = true;
        }
    }
    const bool hybrid = std::ranges::contains(connected, true);
    // Modele, które RetroArch uznaje za XInput bez sprawdzania interfejsu.
    static const std::set<infra::ModelId> kKnown{{0x28de, 0x11ff}, {0x045e, 0x02a1}, {0x045e, 0x028e}};
    std::vector<Port> ports;
    std::size_t next = 0;
    for (const infra::ModelId& id : controllers.dinput) {
        while (next < 3 && !connected.at(next)) {
            ++next;
        }
        if (hybrid && (controllers.xinput.contains(id) || kKnown.contains(id))) {
            ports.push_back({next < 4 && connected.at(next) ? static_cast<int>(next) : -1, {}});
            next = std::min<std::size_t>(next + 1, 4);
        } else {
            ports.push_back({-1, id});
        }
    }
    std::set<std::size_t> used;
    for (std::size_t player = 0; player < 4; ++player) {
        std::size_t port = ports.size();  // gracz bez pada: port bez urządzenia
        if (player < pads.size()) {
            const infra::GamePad& p = pads[player];
            for (port = 0; port < ports.size(); ++port) {
                const Port& at = ports[port];
                const bool same = p.xinput ? at.slot == p.slot
                                           : at.slot < 0 && at.model == infra::ModelId(p.vendor, p.product);
                if (same && !used.contains(port)) {
                    break;
                }
            }
            if (port == ports.size() && !p.xinput) {
                continue;  // RetroArch go nie widzi
            }
            port = port == ports.size() ? static_cast<std::size_t>(p.slot) : port;
            used.insert(port);
        }
        if (port < 16) {
            out["input_player" + std::to_string(player + 1) + "_joypad_index"] = std::to_string(port);
        }
    }
    if (pads.front().xinput) {
        return out;
    }
    // Skróty są zapisane numerami przycisków XInput (0 = A … 9 = R3); nazwy przycisków jak w profilu pada.
    static constexpr std::array<std::string_view, 10> kNames{"b", "a",     "y",      "x",  "l",
                                                             "r", "start", "select", "l3", "r3"};
    std::map<std::string, std::string> profile;
    std::error_code ec;
    for (fs::directory_iterator it(emu_dir / "autoconfig" / "dinput", ec), end; !ec && it != end;
         it.increment(ec)) {
        auto values = read_flat_config(it->path());
        for (auto& [key, value] : values) {
            std::erase(value, '"');
        }
        if (values["input_vendor_id"] == std::to_string(pads.front().vendor) &&
            values["input_product_id"] == std::to_string(pads.front().product)) {
            profile = std::move(values);
            break;
        }
    }
    for (const auto& [key, value] : policy) {
        if (key.ends_with("_btn") && value.size() == 1 && value[0] >= '0' && value[0] <= '9') {
            const auto it = profile.find(
                "input_" + std::string(kNames.at(static_cast<std::size_t>(value[0] - '0'))) + "_btn");
            // Bez profilu skrót jest wyłączony: ten sam numer to na innym padzie inny przycisk.
            out[key] = it == profile.end() || it->second.empty() ? "nul" : it->second;
        }
    }
    return out;
}

namespace {

// ares zapisuje klawisz jako numer na swojej liście, na której F1…F12 to 1…12.
constexpr std::array<std::pair<std::string_view, int>, 7> kAresHotkeys{{{"DecrementStateSlot", 1},
                                                                        {"SaveState", 2},
                                                                        {"IncrementStateSlot", 3},
                                                                        {"LoadState", 4},
                                                                        {"PauseEmulation", 8},
                                                                        {"ToggleFastForward", 9},
                                                                        {"CaptureScreenshot", 12}}};
// Kody klawiszy Qt; F1…F9 i F12 to w melonDS zapisy stanu.
constexpr std::array<std::pair<std::string_view, int>, 2> kMelonHotkeys{
    {{"HK_Pause", 0x01000039}, {"HK_FastForward", 0x0100003A}}};  // F10, F11

std::string ares_key(int number) {
    return "0x1/0/" + std::to_string(number);
}

// Skróty z sekcji `Hotkey` pliku `settings.bml` (`  SaveState: 0x1/0/2;;`).
std::map<std::string, std::string> ares_hotkeys(const fs::path& emu_dir) {
    std::map<std::string, std::string> out;
    std::ifstream f(emu_dir / "settings.bml", std::ios::binary);
    bool inside = false;
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ';' || line.back() == ' ')) {
            line.pop_back();
        }
        if (!line.starts_with(' ')) {
            inside = line == "Hotkey";
            continue;
        }
        const std::size_t colon = line.find(": ");
        if (inside && colon != std::string::npos) {
            const std::size_t name = line.find_first_not_of(' ');
            out[line.substr(name, colon - name)] = line.substr(colon + 2);
        }
    }
    return out;
}

// Klawisz czynności z pliku Flycasta; puste = brak albo spoza F1…F12, Tab i spacji.
std::string flycast_key(const std::map<std::string, std::string>& digital, std::string_view action) {
    for (const auto& [bind, value] : digital) {
        const std::size_t colon = value.find(':');
        if (colon == std::string::npos || std::string_view(value).substr(colon + 1) != action) {
            continue;
        }
        int code = 0;
        std::from_chars(value.data(), std::to_address(value.begin()) + colon, code);
        if (code >= 58 && code <= 69) {
            return "F" + std::to_string(code - 57);
        }
        return code == 43 ? "TAB" : code == 44 ? "SPACE" : "";
    }
    return {};
}

// Emulatory z klawiszami wpisanymi w program.
// shortcut: zmiana tych klawiszy w samym emulatorze nie jest czytana, do zrobienia, gdy ktoś jej użyje.
std::optional<EmuKeys> default_keys(std::string_view family) {
    EmuKeys k;
    if (family == "mgba") {
        k.pause = "CTRL+P";
        k.save = "SHIFT+F1";
        k.load = "F1";
        k.screenshot = "F12";
        k.fast_forward = "TAB";
        k.hold_fast_forward = true;
    } else if (family == "snes9x") {
        k.save = "SHIFT+F1";  // bez pauzy: sam staje, gdy traci okno
        k.load = "F1";
        k.screenshot = "F12";
        k.fast_forward = "TAB";
        k.hold_fast_forward = true;
    } else if (family == "mame") {
        k.pause = "F5";
        k.save = "SHIFT+F6";
        k.load = "SHIFT+F7";
        k.screenshot = "F12";
        k.record = "SHIFT+F12";
        k.fast_forward = "F10";
    } else if (family == "azahar") {
        k.pause = "F4";
        k.save = "CTRL+C";
        k.load = "CTRL+V";
        k.screenshot = "CTRL+P";
    } else if (family == "eden" || family == "citron") {
        k.pause = "F4";
        k.screenshot = "CTRL+P";
        k.fast_forward = "CTRL+U";
    } else if (family == "rpcs3") {
        k.pause = "CTRL+P";  // zapis stanu zamyka grę, więc go nie ma
        k.screenshot = "F12";
        k.record = "F11";
    } else if (family == "xemu") {
        k.pause = "CTRL+P";  // zapis stanu leży na dysku konsoli wspólnym dla gier, więc go nie ma
        k.screenshot = "F12";
    } else if (family == "shadps4") {
        k.pause = "F9";
        k.screenshot = "ALT+F12";
    } else if (family == "cemu" || family == "xenia") {
        k.screenshot = "F12";  // zapisów stanu i pauzy nie mają; Home otwiera menu EmuStart
    } else {
        return std::nullopt;
    }
    return k;
}

}  // namespace

std::vector<std::string> ares_hotkey_args(const fs::path& emu_dir) {
    const auto own = ares_hotkeys(emu_dir);
    std::vector<std::string> out;
    for (const auto& [name, number] : kAresHotkeys) {
        const auto it = own.find(std::string(name));
        if (it == own.end() || it->second.empty()) {
            out.emplace_back("--setting");
            out.push_back(std::format("Hotkey/{}={}", name, ares_key(number)));
        }
    }
    return out;
}

std::map<std::string, std::string> melonds_hotkeys(const fs::path& emu_dir) {
    const auto own = read_ini_section(emu_dir / "melonDS.toml", "Instance0.Keyboard");
    std::map<std::string, std::string> out;
    for (const auto& [name, code] : kMelonHotkeys) {
        const auto it = own.find(std::string(name));
        if (it == own.end() || it->second == "-1") {
            out[std::string(name)] = std::to_string(code);
        }
    }
    return out;
}

EmuKeys emu_keys(std::string_view family, const fs::path& emu_dir) {
    if (auto fixed = default_keys(family)) {
        return *std::move(fixed);
    }
    EmuKeys k;
    k.retroarch = family == "retroarch";
    if (family == "pcsx2" || family == "duckstation") {
        const auto section = read_ini_section(qt_ini(family, emu_dir), "Hotkeys");
        const auto key = [&](const char* name, const char* fallback) {
            const auto it = section.find(name);
            const std::string keys = it == section.end() ? std::string() : qt_keys(it->second);
            return keys.empty() ? std::string(fallback) : keys;
        };
        k.menu = key("OpenPauseMenu", "ESCAPE");
        k.pause = key("TogglePause", "SPACE");
        if (family == "pcsx2") {
            k.next_slot = key("NextSaveStateSlot", "F2");
            k.prev_slot = key("PreviousSaveStateSlot", "SHIFT+F2");
            k.save = key("SaveStateToSlot", "F1");
            k.load = key("LoadStateFromSlot", "F3");
            k.screenshot = key("Screenshot", "F8");
            k.record = key("ToggleVideoCapture", "");
            k.fast_forward = key("ToggleTurbo", "TAB");
        } else {
            k.next_slot = key("SelectNextSaveStateSlot", "F4");
            k.prev_slot = key("SelectPreviousSaveStateSlot", "F3");
            k.save = key("SaveSelectedSaveState", "F2");
            k.load = key("LoadSelectedSaveState", "F1");
            k.screenshot = key("Screenshot", "F10");
            k.record = key("ToggleMediaCapture", "");
            k.fast_forward = key("ToggleFastForward", "");
        }
    } else if (family == "dolphin") {
        const auto section = read_ini_section(emu_dir / "User" / "Config" / "Hotkeys.ini", "Hotkeys");
        const bool on_keyboard = dolphin_on_keyboard(section);
        const auto key = [&](std::size_t i) {
            const auto it = section.find(std::string(kDolphinHotkeys.at(i).first));
            for (const std::string& a :
                 it == section.end() ? std::vector<std::string>() : dolphin_alternatives(it->second)) {
                if (std::string keys = dolphin_keys(a, on_keyboard); !keys.empty()) {
                    return keys;
                }
            }
            return std::string();  // klawisz domyślny należy do innego skrótu gracza
        };
        k.next_slot = key(0);
        k.prev_slot = key(1);
        k.save = key(2);
        k.load = key(3);
        k.pause = key(4);
        k.screenshot = key(5);
        k.fast_forward = key(6);
        k.hold_fast_forward = true;
        k.states = emu_dir / "User" / "StateSaves";
    } else if (family == "ppsspp") {
        const auto section = read_ini_section(ppsspp_controls(emu_dir), "ControlMapping");
        const auto key = [&](const char* name, const char* fallback) {
            const auto it = section.find(name);
            const std::string keys = it == section.end() ? std::string() : ppsspp_keys(it->second);
            return keys.empty() ? std::string(fallback) : keys;
        };
        k.menu = "ESCAPE";
        // Bez pliku działają przypisania domyślne, a w nich Home = pauza.
        k.native_home = section.empty() || std::ranges::any_of(section, [](const auto& entry) {
                            return binds(entry.second, kPpssppHome);
                        });
        k.next_slot = key("Next Slot", "F3");
        k.prev_slot = key("Previous Slot", "");
        k.save = key("Save State", "F2");
        k.load = key("Load State", "F4");
        k.screenshot = key("Screenshot", "");
        k.record = key("Audio/Video Recording", "");
        k.fast_forward = key("SpeedToggle", "GRAVE");
    } else if (family == "ares") {
        const auto own = ares_hotkeys(emu_dir);
        const auto key = [&](std::size_t i) {
            const auto& [name, number] = kAresHotkeys.at(i);
            const auto it = own.find(std::string(name));
            const bool ours = it == own.end() || it->second.empty() || it->second == ares_key(number);
            return ours ? "F" + std::to_string(number) : std::string();
        };
        k.prev_slot = key(0);
        k.save = key(1);
        k.next_slot = key(2);
        k.load = key(3);
        k.pause = key(4);
        k.fast_forward = key(5);
        k.screenshot = key(6);
    } else if (family == "melonds") {
        const auto own = read_ini_section(emu_dir / "melonDS.toml", "Instance0.Keyboard");
        const auto key = [&](std::size_t i, const char* name) {
            const auto it = own.find(std::string(kMelonHotkeys.at(i).first));
            const bool ours = it == own.end() || it->second == "-1" ||
                              it->second == std::to_string(kMelonHotkeys.at(i).second);
            return std::string(ours ? name : "");
        };
        k.pause = key(0, "F10");
        k.save = "SHIFT+F1";
        k.load = "F1";
        k.fast_forward = key(1, "F11");
        k.hold_fast_forward = true;
    } else if (family == "flycast") {
        const auto digital = read_ini_section(emu_dir / "mappings" / "SDL_Keyboard.cfg", "digital");
        k.pause = flycast_key(digital, "btn_pause");
        k.next_slot = flycast_key(digital, "btn_next_slot");
        k.prev_slot = flycast_key(digital, "btn_prev_slot");
        k.save = flycast_key(digital, "btn_quick_save");
        k.load = flycast_key(digital, "btn_jump_state");
        k.screenshot = flycast_key(digital, "btn_screenshot");
        k.fast_forward = flycast_key(digital, "btn_fforward");
    }
    return k;
}

std::optional<PadShortcut> ShortcutReader::update(std::uint16_t buttons, Clock::time_point now) {
    static constexpr std::array<std::pair<int, PadShortcut>, 7> kCombos{
        {{XINPUT_GAMEPAD_Y, PadShortcut::save_next},
         {XINPUT_GAMEPAD_X, PadShortcut::save_here},
         {XINPUT_GAMEPAD_DPAD_UP, PadShortcut::slot_up},
         {XINPUT_GAMEPAD_DPAD_DOWN, PadShortcut::slot_down},
         {XINPUT_GAMEPAD_RIGHT_SHOULDER, PadShortcut::fast_forward},
         {XINPUT_GAMEPAD_RIGHT_THUMB, PadShortcut::screenshot},
         {XINPUT_GAMEPAD_LEFT_THUMB, PadShortcut::record}}};
    const int pressed = buttons & ~before_;
    before_ = buttons;
    if (pressed == 0) {
        return std::nullopt;
    }
    if ((pressed & infra::kPadHome) != 0) {
        pick_until_ = {};
        return PadShortcut::menu;
    }
    if ((buttons & XINPUT_GAMEPAD_BACK) == 0) {
        if (now >= pick_until_) {
            return std::nullopt;
        }
        const bool load = (pressed & XINPUT_GAMEPAD_A) != 0;
        const bool save = (pressed & XINPUT_GAMEPAD_Y) != 0;
        if (load || save || (pressed & XINPUT_GAMEPAD_B) != 0) {
            pick_until_ = {};
        }
        return load   ? std::optional(PadShortcut::load_here)
               : save ? std::optional(PadShortcut::save_here)
                      : std::nullopt;
    }
    for (const auto& [mask, shortcut] : kCombos) {
        if ((pressed & mask) != 0) {
            const bool slot = shortcut == PadShortcut::slot_up || shortcut == PadShortcut::slot_down;
            pick_until_ = slot ? now + 3s : Clock::time_point{};
            return shortcut;
        }
    }
    return std::nullopt;
}

void GameShortcuts::press(PadShortcut shortcut) {
    switch (shortcut) {
        case PadShortcut::menu:
            return infra::send_keys(keys_.menu);
        case PadShortcut::save_next:
            if (!keys_.next_slot.empty()) {
                infra::send_keys(keys_.next_slot);
                std::this_thread::sleep_for(150ms);
            }
            return infra::send_keys(keys_.save);
        case PadShortcut::save_here:
            return infra::send_keys(keys_.save);
        case PadShortcut::load_here:
            return infra::send_keys(keys_.load);
        case PadShortcut::slot_up:
            return infra::send_keys(keys_.prev_slot);
        case PadShortcut::slot_down:
            return infra::send_keys(keys_.next_slot);
        case PadShortcut::fast_forward:
            if (keys_.hold_fast_forward) {
                fast_ = !fast_;
                return infra::key_state(keys_.fast_forward, fast_);
            }
            return infra::send_keys(keys_.fast_forward);
        case PadShortcut::screenshot:
            return infra::send_keys(keys_.screenshot);
        case PadShortcut::record:
            return infra::send_keys(keys_.record);
    }
}

void GameShortcuts::show_menu(bool failed) {
    menu_open_ = true;
    menu_->open({.save = !keys_.save.empty(),
                 .load = !keys_.load.empty(),
                 .save_exit = !keys_.save.empty() && !keys_.load.empty() && !keys_.states.empty(),
                 .failed = failed});
#ifdef _WIN32
    infra::bring_to_front({GetCurrentProcessId()});
#endif
}

// Emulator zapisuje w swoim wątku: czeka na nowy plik, który przestał się zmieniać. Pusty = nie zapisał.
std::string GameShortcuts::save_now() const {
    const auto before = newest_dolphin_state(keys_.states);
    infra::send_keys(keys_.save);
    std::optional<DolphinState> last;
    for (int i = 0; i < 40; ++i) {
        std::this_thread::sleep_for(250ms);
        const auto now = newest_dolphin_state(keys_.states);
        if (now && now != before && now == last && now->size > 0) {
            return now->name;
        }
        last = now;
    }
    return {};
}

void GameShortcuts::act(GameMenuAction action, const std::vector<std::uint32_t>& pids) {
    menu_open_ = false;
    menu_->close();
    // Przycisk, którym gracz wybrał pozycję, nie może trafić do gry.
    for (int i = 0; i < 100 && infra::pad_buttons() != 0; ++i) {
        std::this_thread::sleep_for(15ms);
    }
    if (action == GameMenuAction::exit) {
        infra::close_windows(pids);
        kill_at_ = ShortcutReader::Clock::now() + 15s;
        return;
    }
    infra::bring_to_front(pids);
    std::this_thread::sleep_for(350ms);
    const bool front = infra::has_foreground(pids);
    if (action == GameMenuAction::save_exit) {
        saved_ = front ? save_now() : std::string();
        if (saved_.empty()) {
            return show_menu(true);  // gra stoi dalej, jak przed wyborem
        }
        infra::close_windows(pids);
        kill_at_ = ShortcutReader::Clock::now() + 15s;
        return;
    }
    if (!front) {
        return;
    }
    if (action == GameMenuAction::save || action == GameMenuAction::load) {
        infra::send_keys(action == GameMenuAction::save ? keys_.save : keys_.load);
        std::this_thread::sleep_for(500ms);
    }
    infra::send_keys(keys_.pause);
}

void GameShortcuts::tick(infra::GameProcess& game) {
    if (kill_at_) {
        if (ShortcutReader::Clock::now() >= *kill_at_) {
            game.terminate();
        }
        return;
    }
    const std::uint16_t buttons = infra::pad_buttons();
    const auto shortcut = reader_.update(buttons, ShortcutReader::Clock::now());
    const bool home = shortcut == PadShortcut::menu;
    if (home && keys_.native_home && (infra::xinput_buttons() & infra::kPadHome) != 0) {
        return;
    }
    if (menu_open_) {
        const GameMenuAction action = menu_->action();
        if (home || action != GameMenuAction::none) {
            act(action != GameMenuAction::none ? action : GameMenuAction::back, game.pids());
        }
        return;
    }
    // Select + Home RetroArch obsługuje sam, z profilu pada.
    if (!shortcut || (keys_.retroarch && (!home || (buttons & XINPUT_GAMEPAD_BACK) != 0))) {
        return;
    }
    const auto pids = game.pids();
    if (!infra::has_foreground(pids)) {
        return;  // klawisze poszłyby do cudzego okna
    }
    if (keys_.retroarch) {
        infra::retroarch_command("MENU_TOGGLE");
    } else if (*shortcut != PadShortcut::menu || !keys_.menu.empty()) {
        press(*shortcut);
    } else if (menu_->open) {
        infra::send_keys(keys_.pause);
        show_menu(false);
    }
}

void GameShortcuts::finish() {
    if (fast_) {
        infra::key_state(keys_.fast_forward, false);
    }
    if (menu_open_) {
        menu_->close();
    }
}

}  // namespace es::cli::app
