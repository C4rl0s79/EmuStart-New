#include "es/cli/infra/game_window.hpp"

#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <thread>
#include <utility>

namespace es::cli::infra {

#ifdef _WIN32
namespace {

std::optional<WORD> virtual_key(std::string_view name) {
    if (name.size() >= 2 && name.size() <= 3 && name.front() == 'F') {
        int n = 0;
        for (const char c : name.substr(1)) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            n = n * 10 + (c - '0');
        }
        return n >= 1 && n <= 12 ? std::optional<WORD>(static_cast<WORD>(VK_F1 + n - 1)) : std::nullopt;
    }
    if (name.size() == 1 && name.front() >= 'A' && name.front() <= 'Z') {
        return static_cast<WORD>(name.front());
    }
    static constexpr std::array<std::pair<std::string_view, WORD>, 8> kKeys{{{"SPACE", VK_SPACE},
                                                                             {"ESCAPE", VK_ESCAPE},
                                                                             {"ENTER", VK_RETURN},
                                                                             {"SHIFT", VK_SHIFT},
                                                                             {"CTRL", VK_CONTROL},
                                                                             {"ALT", VK_MENU},
                                                                             {"TAB", VK_TAB},
                                                                             {"GRAVE", VK_OEM_3}}};
    const auto it = std::ranges::find(kKeys, name, &std::pair<std::string_view, WORD>::first);
    return it == kKeys.end() ? std::nullopt : std::optional<WORD>(it->second);
}

std::vector<WORD> keys_of(std::string_view combo) {
    std::vector<WORD> out;
    while (!combo.empty()) {
        const std::size_t plus = combo.find('+');
        const auto key = virtual_key(combo.substr(0, plus));
        if (!key) {
            return {};
        }
        out.push_back(*key);
        combo = plus == std::string_view::npos ? std::string_view() : combo.substr(plus + 1);
    }
    return out;
}

// Kody klawiszy sprzętowe: emulatory czytają stan klawiatury, nie komunikaty okna.
void send(const std::vector<WORD>& keys, bool down) {
    std::vector<INPUT> in;
    in.reserve(keys.size());
    for (const WORD vk : keys) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = vk;
        i.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        i.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0U : static_cast<DWORD>(KEYEVENTF_KEYUP));
        in.push_back(i);
    }
    if (!down) {
        std::ranges::reverse(in);
    }
    if (!in.empty()) {
        SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
    }
}

// Oficjalne `XInputGetState` pomija Home. Pełny stan oddaje funkcja nr 100 tej samej biblioteki (używają jej
// SDL i RetroArch); bez niej działa wszystko poza Home.
DWORD pad_state(DWORD slot, XINPUT_STATE* state) {
    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    static GetState get = [] {
        HMODULE dll = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC full = dll != nullptr ? GetProcAddress(dll, MAKEINTRESOURCEA(100)) : nullptr;
        return full != nullptr ? reinterpret_cast<GetState>(full) : &XInputGetState;
    }();
    return get(slot, state);
}

bool owned_by(HWND window, const ProcessIds& pids) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid != 0 && std::ranges::find(pids, pid) != pids.end();
}

// Widoczne okna procesów, największe pierwsze.
std::vector<HWND> windows_of(const ProcessIds& pids) {
    struct Search {
        const ProcessIds* pids;
        std::vector<std::pair<long long, HWND>> found;
    } search{&pids, {}};
    EnumWindows(
        [](HWND w, LPARAM p) -> BOOL {
            // NOLINTNEXTLINE(performance-no-int-to-ptr): wskaźnik oddany przez EnumWindows
            auto& s = *reinterpret_cast<Search*>(p);
            if (IsWindowVisible(w) != 0 && owned_by(w, *s.pids)) {
                RECT r{};
                GetWindowRect(w, &r);
                s.found.emplace_back(static_cast<long long>(r.right - r.left) * (r.bottom - r.top), w);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    std::ranges::sort(search.found, std::greater<>{}, &std::pair<long long, HWND>::first);
    std::vector<HWND> out;
    out.reserve(search.found.size());
    for (const auto& [area, w] : search.found) {
        out.push_back(w);
    }
    return out;
}

// Bez okien, które nie przyjmują fokusu (pasek i panel Decka).
std::vector<HWND> focusable_windows(const ProcessIds& pids) {
    auto out = windows_of(pids);
    std::erase_if(out, [](HWND w) { return (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0; });
    return out;
}

}  // namespace

std::uint16_t xinput_buttons() {
    // Pytanie o pusty slot jest wolne: puste sprawdzane co 2 s.
    using Clock = std::chrono::steady_clock;
    static thread_local std::array<Clock::time_point, XUSER_MAX_COUNT> retry{};
    const auto now = Clock::now();
    WORD all = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        if (now < retry.at(i)) {
            continue;
        }
        XINPUT_STATE state{};
        if (pad_state(i, &state) == ERROR_SUCCESS) {
            all = static_cast<WORD>(all | state.Gamepad.wButtons);
        } else {
            retry.at(i) = now + std::chrono::seconds(2);
        }
    }
    return all;
}

bool has_foreground(const ProcessIds& pids) {
    HWND w = GetForegroundWindow();
    return w != nullptr && owned_by(w, pids);
}

void bring_to_front(const ProcessIds& pids) {
    // Okno programu schowane przez Deck pokazuje dopiero wątek okna.
    auto windows = focusable_windows(pids);
    for (int i = 0; windows.empty() && i < 50; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        windows = focusable_windows(pids);
    }
    if (windows.empty()) {
        return;
    }
    // Windows oddaje fokus tylko procesowi, który ostatnio dostał klawisz: krótki Alt to odblokowuje.
    send({VK_MENU}, true);
    send({VK_MENU}, false);
    if (IsIconic(windows.front()) != 0) {
        ShowWindow(windows.front(), SW_RESTORE);
    }
    BringWindowToTop(windows.front());
    SetForegroundWindow(windows.front());
}

void close_windows(const ProcessIds& pids) {
    for (HWND w : windows_of(pids)) {
        PostMessageW(w, WM_CLOSE, 0, 0);
    }
}

bool known_key(std::string_view name) {
    return virtual_key(name).has_value();
}

void send_keys(std::string_view combo) {
    const auto keys = keys_of(combo);
    if (keys.empty()) {
        return;
    }
    send(keys, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));  // emulator sprawdza klawisze co klatkę
    send(keys, false);
}

void key_state(std::string_view combo, bool down) {
    send(keys_of(combo), down);
}
#else
// Android sam pokazuje i zamyka okna; pad działa tylko w oknie, które jest na wierzchu.
std::uint16_t xinput_buttons() {
    return 0;
}

bool has_foreground(const ProcessIds& /*pids*/) {
    return false;
}

void bring_to_front(const ProcessIds& /*pids*/) {}

void close_windows(const ProcessIds& /*pids*/) {}

bool known_key(std::string_view /*name*/) {
    return false;
}

void send_keys(std::string_view /*combo*/) {}

void key_state(std::string_view /*combo*/, bool /*down*/) {}
#endif

}  // namespace es::cli::infra
