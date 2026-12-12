// Prawdziwy rejestr, okno UAC i foldery użytkownika dla `GogFinalizer` (Windows API).

#include "es/cli/app/gog_finalizer.hpp"

#include <windows.h>
// po windows.h
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstring>
#include <vector>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

std::wstring wide(std::string_view s) {
    return fs::path(std::u8string(s.begin(), s.end())).wstring();
}

std::string narrow(std::wstring_view s) {
    const std::u8string u = fs::path(s).u8string();
    return {u.begin(), u.end()};
}

struct Key {
    HKEY h = nullptr;
    Key() = default;
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    Key(Key&&) = delete;
    Key& operator=(Key&&) = delete;
    ~Key() {
        if (h != nullptr) {
            RegCloseKey(h);
        }
    }
};

HKEY hive_of(const RegValue& v) {
    return v.hive == RegHive::hklm ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

fs::path known(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p != nullptr) {
        out = p;
    }
    CoTaskMemFree(p);
    return out;
}

}  // namespace

std::optional<RegValue> WindowsRegistry::read(const RegValue& where) {
    Key k;
    const REGSAM view = where.hive == RegHive::hklm ? KEY_WOW64_32KEY : 0;
    if (RegOpenKeyExW(hive_of(where), wide(where.subkey).c_str(), 0, KEY_QUERY_VALUE | view, &k.h) !=
        ERROR_SUCCESS) {
        return std::nullopt;
    }
    const std::wstring name = wide(where.name);
    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(k.h, name.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
        size > 64U * 1024U) {
        return std::nullopt;
    }
    std::vector<BYTE> buf(size + sizeof(wchar_t));
    if (RegQueryValueExW(k.h, name.c_str(), nullptr, &type, buf.data(), &size) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    RegValue out = where;
    if (type == REG_SZ || type == REG_EXPAND_SZ) {
        std::wstring s(reinterpret_cast<const wchar_t*>(buf.data()), size / sizeof(wchar_t));  // NOLINT
        while (!s.empty() && s.back() == L'\0') {
            s.pop_back();
        }
        out.type = type == REG_SZ ? RegType::sz : RegType::expand_sz;
        out.data = narrow(s);
    } else if (type == REG_DWORD && size == sizeof(DWORD)) {
        DWORD d = 0;
        std::memcpy(&d, buf.data(), sizeof d);
        out.type = RegType::dword;
        out.data = std::to_string(d);
    } else {
        out.type = RegType::binary;
        out.data.assign(buf.begin(), buf.begin() + size);
    }
    return out;
}

bool WindowsRegistry::write_user(const RegValue& v) {
    if (v.hive != RegHive::hkcu) {
        return false;  // HKLM tylko przez `reg.exe import` z UAC
    }
    Key k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, wide(v.subkey).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &k.h, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const std::wstring name = wide(v.name);
    if (v.type == RegType::dword) {
        const DWORD d = static_cast<DWORD>(std::stoul(v.data));
        return RegSetValueExW(k.h, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&d),  // NOLINT
                              sizeof d) == ERROR_SUCCESS;
    }
    if (v.type == RegType::binary) {
        return RegSetValueExW(k.h, name.c_str(), 0, REG_BINARY,
                              reinterpret_cast<const BYTE*>(v.data.data()),  // NOLINT
                              static_cast<DWORD>(v.data.size())) == ERROR_SUCCESS;
    }
    const std::wstring s = wide(v.data);
    return RegSetValueExW(k.h, name.c_str(), 0, v.type == RegType::sz ? REG_SZ : REG_EXPAND_SZ,
                          reinterpret_cast<const BYTE*>(s.c_str()),  // NOLINT
                          static_cast<DWORD>((s.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool WindowsRegistry::remove_user(const RegValue& where) {
    if (where.hive != RegHive::hkcu) {
        return false;
    }
    Key k;
    const LSTATUS open = RegOpenKeyExW(HKEY_CURRENT_USER, wide(where.subkey).c_str(), 0, KEY_SET_VALUE, &k.h);
    if (open == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (open != ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS r = RegDeleteValueW(k.h, wide(where.name).c_str());
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
}

bool WindowsRegistry::key_exists(const RegValue& where) {
    Key k;
    const REGSAM view = where.hive != RegHive::hklm ? 0 : where.wow64 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    return RegOpenKeyExW(hive_of(where), wide(where.subkey).c_str(), 0, KEY_QUERY_VALUE | view, &k.h) ==
           ERROR_SUCCESS;
}

bool WindowsRegistry::remove_user_key(const std::string& subkey) {
    const LSTATUS r = RegDeleteTreeW(HKEY_CURRENT_USER, wide(subkey).c_str());
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) {
        return false;
    }
    const LSTATUS k =
        RegDeleteKeyW(HKEY_CURRENT_USER, wide(subkey).c_str());  // RegDeleteTree zostawia sam klucz
    return k == ERROR_SUCCESS || k == ERROR_FILE_NOT_FOUND;
}

ElevatedRun run_elevated(const fs::path& exe, const std::wstring& arguments) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    const std::wstring file = exe.wstring();
    sei.lpFile = file.c_str();
    sei.lpParameters = arguments.c_str();
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr) {
        return {};  // odmowa w oknie UAC (ERROR_CANCELLED) albo brak programu
    }
    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return {true, code};
}

ScriptFolders system_folders(const fs::path& app) {
    ScriptFolders f;
    f.app = app;
    f.documents = known(FOLDERID_Documents);
    f.public_documents = known(FOLDERID_PublicDocuments);
    f.app_data = known(FOLDERID_RoamingAppData);
    f.local_app_data = known(FOLDERID_LocalAppData);
    f.program_data = known(FOLDERID_ProgramData);
    f.saved_games = known(FOLDERID_SavedGames);
    f.profile = known(FOLDERID_Profile);
    wchar_t name[257] = {};
    DWORD len = 257;
    if (GetUserNameW(name, &len) != 0 && len > 0) {              // NOLINT(*-array-to-pointer-decay)
        f.user_name = narrow(std::wstring_view(name, len - 1));  // NOLINT(*-array-to-pointer-decay)
    }
    return f;
}

}  // namespace es::cli::app
