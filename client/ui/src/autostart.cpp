#include "es/ui/autostart.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <array>
#include <system_error>
#include <utility>

namespace es::ui {

#ifdef _WIN32
namespace {
constexpr const wchar_t* kName = L"EmuStart";
}

Autostart::Autostart(std::filesystem::path program, std::wstring base)
    : program_(std::move(program)),
      run_(base + L"\\Run"),
      approved_(std::move(base) + L"\\Explorer\\StartupApproved\\Run") {
    program_.make_preferred();
}

std::wstring Autostart::command() const {
    return L"\"" + program_.wstring() + L"\" " + kDeckArg;
}

std::wstring Autostart::entry() const {
    std::array<wchar_t, 2048> text{};
    auto bytes = static_cast<DWORD>(sizeof(text));
    return RegGetValueW(HKEY_CURRENT_USER, run_.c_str(), kName, RRF_RT_REG_SZ, nullptr, text.data(),
                        &bytes) == ERROR_SUCCESS
               ? std::wstring(text.data())
               : std::wstring();
}

// Menedżer zadań zostawia wpis, a obok zapisuje, że jest wyłączony: nieparzysty pierwszy bajt.
bool Autostart::blocked() const {
    std::array<BYTE, 64> state{};
    auto bytes = static_cast<DWORD>(sizeof(state));
    return RegGetValueW(HKEY_CURRENT_USER, approved_.c_str(), kName, RRF_RT_REG_BINARY, nullptr, state.data(),
                        &bytes) == ERROR_SUCCESS &&
           (state[0] & 1U) != 0;
}

bool Autostart::on() const {
    const std::wstring now = entry();
    return !now.empty() && _wcsicmp(now.c_str(), command().c_str()) == 0 && !blocked();
}

bool Autostart::set(bool on) const {
    if (!on) {
        if (const std::wstring now = entry(); now.empty() || _wcsicmp(now.c_str(), command().c_str()) != 0) {
            return true;  // nie ma wpisu albo należy do innej instalacji
        }
        return RegDeleteKeyValueW(HKEY_CURRENT_USER, run_.c_str(), kName) == ERROR_SUCCESS;
    }
    const std::wstring text = command();
    if (RegSetKeyValueW(HKEY_CURRENT_USER, run_.c_str(), kName, REG_SZ, text.c_str(),
                        static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS) {
        return false;
    }
    RegDeleteKeyValueW(HKEY_CURRENT_USER, approved_.c_str(), kName);  // włączone teraz przez gracza
    return !blocked();
}

void Autostart::follow() const {
    const std::wstring now = entry();
    const auto end = now.find(L'"', 1);
    if (now.empty() || now.front() != L'"' || end == std::wstring::npos) {
        return;
    }
    const std::filesystem::path old = now.substr(1, end - 1);
    std::error_code ec;
    if (!std::filesystem::exists(old.root_path(), ec) || ec) {
        return;  // odłączony dysk albo udział: tamten program wróci
    }
    if (!std::filesystem::exists(old, ec) && !ec) {
        const std::wstring text = command();
        RegSetKeyValueW(HKEY_CURRENT_USER, run_.c_str(), kName, REG_SZ, text.c_str(),
                        static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
    }
}
#else
Autostart::Autostart(std::filesystem::path program, std::wstring /*base*/) : program_(std::move(program)) {}

bool Autostart::on() const {
    return false;
}

bool Autostart::set(bool on) const {
    return !on;  // Android nie pozwala aplikacji samej się włączać
}

void Autostart::follow() const {}
#endif

}  // namespace es::ui
