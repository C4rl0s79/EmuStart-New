#pragma once

// Uruchamianie klienta razem z Windows (8-16): wpis konta użytkownika, bez uprawnień administratora.

#include <filesystem>
#include <string>

namespace es::ui {

inline constexpr const wchar_t* kDeckArg = L"--deck";  // start z Windows: okno programu zostaje schowane

class Autostart {
public:
    // `base`: klucz w HKCU; inny tylko w testach.
    explicit Autostart(std::filesystem::path program,
                       std::wstring base = L"Software\\Microsoft\\Windows\\CurrentVersion");

    // Wpis wskazuje ten program i gracz nie wyłączył go w Menedżerze zadań.
    [[nodiscard]] bool on() const;
    bool set(bool on) const;  // false = Windows odmówił
    // Przeniesiony folder programu: wpis idzie za nim. Wpis innej, istniejącej instalacji zostaje.
    void follow() const;

private:
    [[nodiscard]] std::wstring command() const;
    [[nodiscard]] std::wstring entry() const;
    [[nodiscard]] bool blocked() const;

    std::filesystem::path program_;
    std::wstring run_;
    std::wstring approved_;
};

}  // namespace es::ui
