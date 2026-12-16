// Prawdziwy rejestr, okno UAC i foldery użytkownika dla `GogFinalizer` (Windows API).

#include "es/cli/app/gog_exec.hpp"
#include "es/cli/app/gog_finalizer.hpp"

#include <windows.h>
// po windows.h
#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#include <softpub.h>
#include <wintrust.h>

#include <charconv>
#include <cstring>
#include <vector>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

std::wstring wide(std::string_view s) {
    return common::path_of(s).wstring();
}

std::string narrow(std::wstring_view s) {
    return common::utf8_of(fs::path(s));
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

REGSAM reg_view(const RegValue& where) {
    return where.hive != RegHive::hklm ? 0 : where.wow64 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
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
    const REGSAM view = reg_view(where);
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
        DWORD d = 0;
        const auto [ptr, ec] = std::from_chars(v.data.data(), v.data.data() + v.data.size(), d);
        if (ec != std::errc{} || ptr != v.data.data() + v.data.size()) {
            return false;
        }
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
    const REGSAM view = reg_view(where);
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

namespace {

bool already_elevated() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return false;
    }
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    const bool ok =
        GetTokenInformation(token, TokenElevation, &e, sizeof e, &n) != 0 && e.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

ElevatedRun launch_elevated(const fs::path& exe, const std::wstring& arguments, int show,
                            const fs::path& cwd = {}) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    // Bez okna błędu Windows: błąd (np. „Niepoprawna funkcja” z ramdysku) pokazuje klient.
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    // W `es-elevate` (5c-23) proces już ma podniesienie: „runas” pokazałby kolejne okno UAC.
    sei.lpVerb = already_elevated() ? nullptr : L"runas";
    const std::wstring file = exe.wstring();
    sei.lpFile = file.c_str();
    sei.lpParameters = arguments.c_str();
    const std::wstring dir = cwd.wstring();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = show;
    if (ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr) {
        const DWORD err = GetLastError();
        return {false, 0, err != 0 ? static_cast<std::uint32_t>(err) : 1U};  // ERROR_CANCELLED = odmowa w UAC
    }
    constexpr DWORD kHiddenTimeoutMs = 10U * 60U * 1000U;
    const DWORD wait_ms = show == SW_HIDE ? kHiddenTimeoutMs : INFINITE;
    if (WaitForSingleObject(sei.hProcess, wait_ms) == WAIT_TIMEOUT) {
        TerminateProcess(sei.hProcess, 1);
        CloseHandle(sei.hProcess);
        return {false, 0, WAIT_TIMEOUT};
    }
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return {true, code};
}

// SHA-256 pliku czytanego przez `h` od początku.
std::optional<std::string> sha256_of(HANDLE h) {
    LARGE_INTEGER zero{};
    if (SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) == 0) {
        return std::nullopt;
    }
    crypto::Sha256 hasher;
    std::vector<std::uint8_t> buf(std::size_t{1} << 20U);
    for (;;) {
        DWORD got = 0;
        if (ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) == 0) {
            return std::nullopt;
        }
        if (got == 0) {
            break;
        }
        hasher.update(std::span<const std::uint8_t>(buf.data(), got));
    }
    const auto digest = hasher.finalize();
    return crypto::to_hex(digest);
}

// Podmiot podpisującego, gdy podpis Authenticode jest ważny (łańcuch do zaufanego korzenia); nullopt = brak
// albo nieważny. Odwołania certyfikatów nie są sprawdzane (instalacja działa też bez sieci).
std::optional<std::string> authenticode_signer(const fs::path& file, HANDLE h) {
    const std::wstring path = file.wstring();
    WINTRUST_FILE_INFO fi{};
    fi.cbStruct = sizeof fi;
    fi.pcwszFilePath = path.c_str();
    fi.hFile = h;
    WINTRUST_DATA wd{};
    wd.cbStruct = sizeof wd;
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_SAFER_FLAG | WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &wd);
    std::optional<std::string> signer;
    if (status == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* prov = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sgnr =
            prov != nullptr ? WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0) : nullptr;
        if (sgnr != nullptr && sgnr->csCertChain > 0 && sgnr->pasCertChain != nullptr &&
            sgnr->pasCertChain[0].pCert != nullptr) {
            std::wstring name(256, L'\0');
            const DWORD n = CertGetNameStringW(sgnr->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0,
                                               nullptr, name.data(), static_cast<DWORD>(name.size()));
            if (n > 1) {
                name.resize(n - 1);
                signer = narrow(name);
            }
        }
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &wd);
    return signer;
}

}  // namespace

ElevatedRun run_elevated(const fs::path& exe, const std::wstring& arguments) {
    return launch_elevated(exe, arguments, SW_HIDE);
}

ElevatedRun run_elevated_in(const fs::path& exe, const std::wstring& arguments, const fs::path& cwd) {
    return launch_elevated(exe, arguments, SW_HIDE, cwd);
}

ElevatedRun run_hidden(const fs::path& exe, const std::wstring& arguments, const fs::path& cwd) {
    std::wstring cmdline = L"\"" + exe.wstring() + L"\" " + arguments;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = cwd.wstring();
    if (CreateProcessW(exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       dir.empty() ? nullptr : dir.c_str(), &si, &pi) == 0) {
        return {false, 0, static_cast<std::uint32_t>(GetLastError())};
    }
    CloseHandle(pi.hThread);
    // Limit 10 minut: zawieszony skrypt producenta nie blokuje instalacji.
    const DWORD wait = WaitForSingleObject(pi.hProcess, 10U * 60U * 1000U);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &code);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hProcess);
    return {true, code};
}

RedistOutcome run_redist_checked(const fs::path& exe, const std::wstring& arguments, std::string_view id) {
    // Jeden uchwyt od sprawdzenia do końca instalatora: nikt nie zapisze, nie usunie ani nie przeniesie
    // pliku.
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return {RedistOutcome::Kind::failed, 0, "nie można otworzyć instalatora"};
    }
    const auto sha = sha256_of(h);
    const auto signer = authenticode_signer(exe, h);
    const std::string note =
        "podpis: " + signer.value_or("brak lub nieważny") + ", sha256: " + sha.value_or("?");
    if (!sha || !((signer && trusted_signer(*signer)) || known_sha256(id, *sha))) {
        CloseHandle(h);
        return {RedistOutcome::Kind::rejected, 0, note};
    }
    // `.msi`: podpis sprawdzony na pliku pakietu, uruchamia go systemowy msiexec (argumenty stałe).
    const bool msi = _wcsicmp(exe.extension().c_str(), L".msi") == 0;
    wchar_t sys[MAX_PATH] = {};
    const UINT len = msi ? GetSystemDirectoryW(sys, MAX_PATH) : 0;  // NOLINT(*-array-to-pointer-decay)
    if (msi && (len == 0 || len >= MAX_PATH)) {
        CloseHandle(h);
        return {RedistOutcome::Kind::failed, 0, note};
    }
    const ElevatedRun run =
        msi ? launch_elevated(
                  fs::path(std::wstring(sys, len)) / "msiexec.exe",  // NOLINT(*-array-to-pointer-decay)
                  L"/i \"" + exe.wstring() + L"\" /qn /norestart", SW_SHOWNORMAL)
            : launch_elevated(exe, arguments, SW_SHOWNORMAL);  // okno widoczne: nie zawiśnie ukryte
    CloseHandle(h);
    if (!run.launched && run.error == kUacCancelled) {
        return {RedistOutcome::Kind::declined, 0, note};
    }
    if (!run.launched) {
        // ERROR_INVALID_FUNCTION: dysk spoza menedżera woluminów (np. ramdysk ImDisk) — Windows nie uruchamia
        // z niego programów jako administrator.
        return {RedistOutcome::Kind::failed, 0,
                "Windows nie uruchomił instalatora jako administrator: " +
                    common::system_error_text(static_cast<int>(run.error)) +
                    (run.error == ERROR_INVALID_FUNCTION
                         ? " (folder EmuStart leży na dysku, z którego Windows nie uruchamia programów jako "
                           "administrator, np. ramdysk — przenieś go na zwykły dysk)"
                         : "")};
    }
    return {redist_exit_ok(run.exit_code) ? RedistOutcome::Kind::done : RedistOutcome::Kind::failed,
            run.exit_code, note};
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
