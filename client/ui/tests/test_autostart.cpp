#include "es/ui/autostart.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <array>
#include <string>

using es::ui::Autostart;

namespace {

// Własny klucz testu; prawdziwy autostart zostaje nietknięty.
struct Key {
    std::wstring path = L"Software\\EmuStartTest-" + std::to_wstring(GetCurrentProcessId());
    Key() = default;
    ~Key() { RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str()); }
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    Key(Key&&) = delete;
    Key& operator=(Key&&) = delete;
};

std::filesystem::path self() {
    std::array<wchar_t, 1024> name{};
    GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    return name.data();
}

}  // namespace

TEST_CASE("8-16: autostart entry is written, read and removed", "[deck]") {
    const Key key;
    const Autostart a(self(), key.path);
    CHECK_FALSE(a.on());
    CHECK(a.set(false));
    REQUIRE(a.set(true));
    CHECK(a.on());

    // Wyłączony w Menedżerze zadań; ponowne włączenie w programie to kasuje.
    const std::array<BYTE, 12> off{3};
    RegSetKeyValueW(HKEY_CURRENT_USER, (key.path + L"\\Explorer\\StartupApproved\\Run").c_str(), L"EmuStart",
                    REG_BINARY, off.data(), static_cast<DWORD>(off.size()));
    CHECK_FALSE(a.on());
    REQUIRE(a.set(true));
    CHECK(a.on());
    CHECK(a.set(false));
    CHECK_FALSE(a.on());
}

TEST_CASE("8-16: autostart follows a moved program only", "[deck]") {
    const Key key;
    const Autostart gone(self().parent_path() / "nie-ma" / "es-client.exe", key.path);
    const Autostart here(self(), key.path);
    here.follow();
    CHECK_FALSE(here.on());  // bez wpisu nic nie powstaje
    REQUIRE(gone.set(true));
    here.follow();
    CHECK(here.on());
    std::wstring drive;
    for (wchar_t c = L'D'; c <= L'Z' && drive.empty(); ++c) {
        if ((GetLogicalDrives() & (1U << (c - L'A'))) == 0) {
            drive = std::wstring(1, c) + L":\\";
        }
    }
    if (!drive.empty()) {
        const Autostart unplugged(std::filesystem::path(drive) / "es-client.exe", key.path);
        REQUIRE(unplugged.set(true));
        here.follow();
        CHECK(unplugged.on());  // dysk odłączony: wpis czeka na niego
        REQUIRE(here.set(true));
    }
    gone.follow();  // `here` istnieje: jego wpis zostaje
    CHECK(here.on());
    CHECK(gone.set(false));
    CHECK(here.on());
}
