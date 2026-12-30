#include "es/cli/infra/pads.hpp"

#include "es/cli/infra/game_window.hpp"

#ifdef _WIN32
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
// clang-format off
#include <dinput.h>
// clang-format on
#endif

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <utility>

namespace es::cli::infra {

namespace {

struct Shared {
    std::mutex mu;
    std::vector<GamePad> pads;
    std::vector<std::string> order;
    std::atomic<std::uint16_t> sdl_buttons{0};
};

Shared& shared() {
    static Shared s;
    return s;
}

// Porządek bez udziału gracza; nie zależy od kolejności podłączania padów XInput w SDL.
auto windows_order(const GamePad& p) {
    return std::pair(!p.xinput, p.xinput ? p.slot : 0);
}

}  // namespace

void set_pads(std::vector<GamePad> pads) {
    const std::lock_guard lock(shared().mu);
    shared().pads = std::move(pads);
}

void set_sdl_buttons(std::uint16_t mask) noexcept {
    shared().sdl_buttons = mask;
}

void identify_pads(std::vector<GamePad>& pads) {
    std::ranges::stable_sort(pads, {}, windows_order);
    std::map<std::string, int> seen;
    for (GamePad& p : pads) {
        const std::string serial = p.id.empty() ? "" : ":" + p.id;
        p.id = std::format("{}:{:04x}:{:04x}{}", p.xinput ? "xinput" : "sdl", p.vendor, p.product, serial);
        if (const int n = ++seen[p.id]; n > 1) {
            p.id += "#" + std::to_string(n);
        }
    }
}

void set_pad_order(std::vector<std::string> ids) {
    const std::lock_guard lock(shared().mu);
    shared().order = std::move(ids);
}

std::vector<GamePad> in_player_order(std::vector<GamePad> pads, const std::vector<std::string>& order) {
    std::ranges::stable_sort(pads, {}, [&](const GamePad& p) {
        return std::pair(std::ranges::find(order, p.id) - order.begin(), windows_order(p));
    });
    return pads;
}

std::vector<GamePad> player_pads() {
    const std::lock_guard lock(shared().mu);
    return in_player_order(shared().pads, shared().order);
}

#ifdef _WIN32
GameControllers game_controllers() {
    GameControllers out;
    IDirectInput8W* input = nullptr;
    if (SUCCEEDED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                                     reinterpret_cast<void**>(&input), nullptr))) {
        input->EnumDevices(
            DI8DEVCLASS_GAMECTRL,
            [](const DIDEVICEINSTANCEW* d, void* list) -> BOOL {
                static_cast<std::vector<ModelId>*>(list)->emplace_back(LOWORD(d->guidProduct.Data1),
                                                                       HIWORD(d->guidProduct.Data1));
                return DIENUM_CONTINUE;
            },
            &out.dinput, DIEDFL_ATTACHEDONLY);
        input->Release();
    }
    UINT count = 0;
    GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> devices(count);
    count = GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST));
    devices.resize(count == static_cast<UINT>(-1) ? 0 : count);
    for (const RAWINPUTDEVICELIST& d : devices) {
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof info;
        UINT size = sizeof info;
        std::wstring name(512, L'\0');
        auto length = static_cast<UINT>(name.size());
        if (d.dwType != RIM_TYPEHID ||
            GetRawInputDeviceInfoW(d.hDevice, RIDI_DEVICEINFO, &info, &size) == static_cast<UINT>(-1) ||
            GetRawInputDeviceInfoW(d.hDevice, RIDI_DEVICENAME, name.data(), &length) ==
                static_cast<UINT>(-1)) {
            continue;
        }
        if (name.contains(L"IG_") || name.contains(L"ig_")) {
            out.xinput.emplace(static_cast<std::uint16_t>(info.hid.dwVendorId),
                               static_cast<std::uint16_t>(info.hid.dwProductId));
        }
    }
    return out;
}
#else
GameControllers game_controllers() {
    return {};
}
#endif

std::uint16_t pad_buttons() {
    return static_cast<std::uint16_t>(xinput_buttons() | shared().sdl_buttons);
}

}  // namespace es::cli::infra
