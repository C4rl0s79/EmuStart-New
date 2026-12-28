#pragma once

// Pad i skróty emulatorów (6b-21), port `ingame.py` i `hotkey.py` z EmustartNXT: przytrzymany Select +
// przycisk robi to samo w każdym emulatorze. Home otwiera menu. RetroArch ma skróty z Select we własnych
// ustawieniach (`default_emu_policy`), od EmuStart dostaje tylko Home.

#include "es/cli/infra/pads.hpp"
#include "es/cli/infra/process.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

// Klawisze emulatora (`F2`, `CTRL+F11`); puste = emulator nie ma takiego skrótu.
struct EmuKeys {
    std::string menu;  // własne menu pauzy; puste = menu EmuStart
    std::string pause;
    std::string next_slot;
    std::string prev_slot;
    std::string save;
    std::string load;
    std::string screenshot;
    std::string record;
    std::string fast_forward;
    std::filesystem::path states;    // folder stanów, z którym „Zapisz i wyjdź” umie wrócić do gry (8-69)
    bool native_home = false;        // Home pada XInput emulator obsługuje sam
    bool retroarch = false;          // tylko Home, poleceniem do RetroArcha
    bool hold_fast_forward = false;  // przyspieszenie działa, dopóki klawisz jest wciśnięty
};

// Dopisuje przypisania pada i skróty, których w ustawieniach emulatora nie ma; ustawione przez gracza
// zostają. Przypisania wpisane przez EmuStart przechodzą na `pads`, pierwszy = gracz 1 (6b-22).
[[nodiscard]] std::expected<void, std::string> prepare_emu_input(
    std::string_view family, const std::filesystem::path& emu_dir,
    const std::vector<infra::GamePad>& pads = {});
// RetroArch na czas jednej gry (6b-22): numery portów graczy i, gdy gracz 1 ma pada spoza XInput, skróty z
// `policy` przeliczone na przyciski tego pada według jego profilu w `autoconfig`.
[[nodiscard]] std::map<std::string, std::string> retroarch_pads(
    const std::filesystem::path& emu_dir, const std::vector<infra::GamePad>& pads,
    const infra::GameControllers& controllers, const std::map<std::string, std::string>& policy);
// Emulator na SDL widzi tylko pady graczy, bez atrap odbiornika; same pady XInput albo inny emulator = nic.
[[nodiscard]] infra::EnvVars pad_environment(std::string_view family,
                                             const std::vector<infra::GamePad>& pads);
// Skróty na czas gry dla emulatorów, które domyślnie ich nie mają (8-78); ustawione przez gracza zostają.
// ares: opcje startu, melonDS: `melonDS.toml`.
[[nodiscard]] std::vector<std::string> ares_hotkey_args(const std::filesystem::path& emu_dir);
[[nodiscard]] std::map<std::string, std::string> melonds_hotkeys(const std::filesystem::path& emu_dir);
[[nodiscard]] EmuKeys emu_keys(std::string_view family, const std::filesystem::path& emu_dir);

enum class PadShortcut {
    menu,
    save_next,
    save_here,
    load_here,
    slot_up,
    slot_down,
    fast_forward,
    screenshot,
    record
};

// Z kolejnych odczytów przycisków (maska XInput) wybiera skrót; Home = menu bez Select. Po wyborze slotu
// przez 3 s samo A wczytuje, Y zapisuje, B anuluje.
class ShortcutReader {
public:
    using Clock = std::chrono::steady_clock;
    [[nodiscard]] std::optional<PadShortcut> update(std::uint16_t buttons, Clock::time_point now);

private:
    std::uint16_t before_ = 0;
    Clock::time_point pick_until_{};
};

enum class GameMenuAction { none, back, save, load, save_exit, exit };

// Menu EmuStart nad grą, której emulator nie ma własnego. Funkcje wołane z wątku, który czeka na koniec gry.
struct GameMenu {
    struct Offer {  // co emulator umie i na co pozwala tryb gry
        bool save = false;
        bool load = false;
        bool save_exit = false;
        bool failed = false;  // „Zapisz i wyjdź” nie zapisało stanu, gra działa dalej
    };
    std::function<void(const Offer&)> open;
    std::function<void()> close;
    std::function<GameMenuAction()> action;  // wybór gracza, raz; `none` = jeszcze nic
};

// Skróty jednej uruchomionej gry; `tick` co ok. 16 ms.
class GameShortcuts {
public:
    GameShortcuts(EmuKeys keys, const GameMenu& menu) : keys_(std::move(keys)), menu_(&menu) {}
    void tick(infra::GameProcess& game);
    void finish();  // gra się skończyła
    // Stan z „Zapisz i wyjdź”; pusty = gracz wyszedł inaczej.
    [[nodiscard]] const std::string& saved_state() const { return saved_; }

private:
    void press(PadShortcut shortcut);
    void show_menu(bool failed);
    [[nodiscard]] std::string save_now() const;
    void act(GameMenuAction action, const std::vector<std::uint32_t>& pids);

    EmuKeys keys_;
    const GameMenu* menu_;
    ShortcutReader reader_;
    std::string saved_;
    bool menu_open_ = false;
    bool fast_ = false;
    std::optional<ShortcutReader::Clock::time_point> kill_at_;
};

}  // namespace es::cli::app
