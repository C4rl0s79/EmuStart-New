#include "es/cli/infra/process.hpp"

#ifdef _WIN32
#include <windows.h>
// po windows.h
#include <shellapi.h>
#include <tlhelp32.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cwctype>
#include <map>
#include <string_view>
#include <system_error>
#include <utility>

namespace es::cli::infra {

namespace {

#ifdef _WIN32
std::unexpected<std::string> win_fail(const std::string& what) {
    return std::unexpected(what + ": " + std::system_category().message(static_cast<int>(GetLastError())));
}
#endif

}  // namespace

std::optional<std::wstring> script_args(const std::vector<std::wstring>& argv) {
    std::wstring line;
    for (const std::wstring& a : argv) {
        if (a.find_first_of(L"\"%\r\n") != std::wstring::npos || a.find(L'\0') != std::wstring::npos) {
            return std::nullopt;
        }
        const bool quote =
            line.empty() || a.empty() || a.find_first_of(L" \t&|<>^(),;=") != std::wstring::npos;
        line += (line.empty() ? L"" : L" ") + (quote ? L"\"" + a + L"\"" : a);
    }
    return L"/d /v:off /s /c \"" + line + L"\"";
}

#ifdef _WIN32
namespace {

// Środowisko klienta z dopisanymi zmiennymi, w postaci dla `CreateProcessW` (posortowane, podwójne zero).
std::wstring environment_with(const EnvVars& extra) {
    const auto less = [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    };
    std::map<std::wstring, std::wstring, decltype(less)> all(less);
    wchar_t* const own = GetEnvironmentStringsW();
    for (const wchar_t* p = own; p != nullptr && *p != L'\0'; p += wcslen(p) + 1) {
        const std::wstring_view line(p);
        const std::size_t eq = line.find(L'=', 1);  // „=C:=…” zaczyna się od znaku równości
        if (eq != std::wstring_view::npos) {
            all.insert_or_assign(std::wstring(line.substr(0, eq)), std::wstring(line.substr(eq + 1)));
        }
    }
    if (own != nullptr) {
        FreeEnvironmentStringsW(own);
    }
    for (const auto& [name, value] : extra) {
        all.insert_or_assign(name, value);
    }
    std::wstring out;
    for (const auto& [name, value] : all) {
        out.append(name).append(1, L'=').append(value).append(1, L'\0');
    }
    out.push_back(L'\0');
    return out;
}

}  // namespace

FileResult<GameProcess> GameProcess::start(const std::filesystem::path& exe,
                                           const std::vector<std::wstring>& args,
                                           const std::filesystem::path& cwd, const EnvVars& env) {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr) {
        return win_fail("Job Object");
    }
    HANDLE port =
        CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);  // NOLINT(performance-no-int-to-ptr)
    GameProcess self(job, port);
    if (port == nullptr) {
        return win_fail("port zakończenia");
    }
    // Gra może sama wyjść z zadania (np. launcher, który uruchamia właściwą grę z flagą breakaway).
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT assoc{job, port};
    if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) == 0 ||
        SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &assoc, sizeof assoc) ==
            0) {
        return win_fail("ustawienia Job Object");
    }
    std::vector<std::wstring> argv{exe.wstring()};
    argv.insert(argv.end(), args.begin(), args.end());
    std::wstring cmdline = quote_argv(argv);
    std::wstring app = exe.wstring();
    std::wstring ext = exe.extension().wstring();
    std::ranges::transform(ext, ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    if (ext == L".bat" || ext == L".cmd") {
        const auto tail = script_args(argv);
        if (!tail) {
            return std::unexpected(
                std::string("uruchomienie gry: skrypt z \" albo % w ścieżce lub argumentach"));
        }
        std::array<wchar_t, MAX_PATH> sys{};
        const UINT n = GetSystemDirectoryW(sys.data(), static_cast<UINT>(sys.size()));
        if (n == 0 || n >= sys.size()) {
            return win_fail("katalog systemowy");
        }
        app = std::wstring(sys.data(), n) + L"\\cmd.exe";
        cmdline = L"cmd.exe " + *tail;
    }
    std::wstring block = env.empty() ? std::wstring() : environment_with(env);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(app.c_str(), cmdline.data(), nullptr, nullptr, FALSE,
                       CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, env.empty() ? nullptr : block.data(),
                       cwd.c_str(), &si, &pi) == 0) {
        if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
            return start_elevated(exe, args, cwd);
        }
        return win_fail("uruchomienie gry");
    }
    if (AssignProcessToJobObject(job, pi.hProcess) == 0) {
        auto err = win_fail("przypisanie gry do Job Object");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return err;
    }
    if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {  // PROC-001: gra zostałaby zawieszona
        auto err = win_fail("wznowienie gry");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return err;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return self;
}

FileResult<GameProcess> GameProcess::start_elevated(const std::filesystem::path& exe,
                                                    const std::vector<std::wstring>& args,
                                                    const std::filesystem::path& cwd) {
    const std::wstring file = exe.wstring();
    const std::wstring params = quote_argv(args);
    const std::wstring dir = cwd.wstring();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = file.c_str();
    sei.lpParameters = params.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr) {
        if (GetLastError() == ERROR_CANCELLED) {
            return std::unexpected(std::string("gra wymaga uprawnień administratora — odmowa w oknie UAC"));
        }
        return win_fail("uruchomienie gry jako administrator");
    }
    GameProcess self(nullptr, nullptr);
    self.process_ = sei.hProcess;
    return self;
}

GameProcess::GameProcess(GameProcess&& other) noexcept
    : job_(std::exchange(other.job_, nullptr)),
      port_(std::exchange(other.port_, nullptr)),
      process_(std::exchange(other.process_, nullptr)),
      finished_(other.finished_) {}

GameProcess& GameProcess::operator=(GameProcess&& other) noexcept {
    if (this != &other) {
        close();
        job_ = std::exchange(other.job_, nullptr);
        port_ = std::exchange(other.port_, nullptr);
        process_ = std::exchange(other.process_, nullptr);
        finished_ = other.finished_;
    }
    return *this;
}

GameProcess::~GameProcess() {
    close();
}

void GameProcess::close() noexcept {
    if (job_ != nullptr) {
        CloseHandle(job_);
        job_ = nullptr;
    }
    if (port_ != nullptr) {
        CloseHandle(port_);
        port_ = nullptr;
    }
    if (process_ != nullptr) {
        CloseHandle(process_);
        process_ = nullptr;
    }
}

FileResult<bool> GameProcess::wait(std::chrono::milliseconds timeout) {
    if (process_ != nullptr && !finished_) {
        const DWORD r = WaitForSingleObject(
            process_, static_cast<DWORD>(std::clamp<long long>(timeout.count(), 0, 0xFFFF'FFFELL)));
        if (r == WAIT_FAILED) {
            return win_fail("oczekiwanie na koniec gry");
        }
        finished_ = r == WAIT_OBJECT_0;
        return finished_;
    }
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!finished_) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() < 0) {
            return false;
        }
        DWORD msg = 0;
        ULONG_PTR key = 0;
        LPOVERLAPPED ov = nullptr;
        if (GetQueuedCompletionStatus(port_, &msg, &key, &ov, static_cast<DWORD>(left.count())) == 0) {
            if (GetLastError() == WAIT_TIMEOUT) {
                return false;
            }
            return win_fail("oczekiwanie na koniec gry");
        }
        finished_ = msg == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO;
    }
    return true;
}

std::vector<std::uint32_t> GameProcess::pids() const {
    if (process_ != nullptr) {
        return {GetProcessId(process_)};
    }
    // Ponad 64 procesy jednej gry się nie zdarzają; nadmiar Windows pomija.
    alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST)
        std::array<std::byte, sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 64 * sizeof(ULONG_PTR)>
            buffer{};
    auto* const list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buffer.data());
    if (QueryInformationJobObject(job_, JobObjectBasicProcessIdList, buffer.data(),
                                  static_cast<DWORD>(buffer.size()), nullptr) == 0 &&
        GetLastError() != ERROR_MORE_DATA) {
        return {};
    }
    std::vector<std::uint32_t> out;
    out.reserve(list->NumberOfProcessIdsInList);
    const ULONG_PTR* const ids = &list->ProcessIdList[0];
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        out.push_back(static_cast<std::uint32_t>(ids[i]));
    }
    return out;
}

void GameProcess::terminate() noexcept {
    if (process_ != nullptr) {
        TerminateProcess(process_, 1);
    } else {
        TerminateJobObject(job_, 1);
    }
}

bool running_under(const std::filesystem::path& dir) {
    std::error_code ec;
    const auto real = std::filesystem::weakly_canonical(dir, ec);
    const std::wstring prefix = (ec ? dir : real).wstring() + L'\\';
    // Ścieżkę programu z ramdysku Windows podaje z nazwą urządzenia zamiast litery dysku.
    std::wstring device(1024, L'\0');
    const bool letter =
        prefix.size() > 2 && prefix[1] == L':' &&
        QueryDosDeviceW(prefix.substr(0, 2).c_str(), device.data(), static_cast<DWORD>(device.size())) != 0;
    device =
        letter ? device.c_str() + prefix.substr(2) : prefix;  // NOLINT(readability-redundant-string-cstr)
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr)
        return false;
    }
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    std::wstring image(32768, L'\0');
    for (BOOL ok = Process32FirstW(list, &entry); ok != 0 && !found; ok = Process32NextW(list, &entry)) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (p == nullptr) {
            continue;  // proces systemu albo innego konta
        }
        auto size = static_cast<DWORD>(image.size());
        const bool known = QueryFullProcessImageNameW(p, 0, image.data(), &size) != 0;
        // Program uruchomiony przez skróconą nazwę folderu (`NAZWA~1`) tak też się przedstawia.
        if (known && std::wstring_view(image.data(), size).contains(L'~')) {
            const std::wstring as_run(image.data(), size);
            const DWORD full =
                GetLongPathNameW(as_run.c_str(), image.data(), static_cast<DWORD>(image.size()));
            if (full != 0 && full < image.size()) {
                size = full;
            } else {
                std::ranges::copy(as_run, image.begin());
            }
        }
        found = known &&
                std::ranges::any_of(
                    std::array<const std::wstring*, 2>{&prefix, &device}, [&](const std::wstring* folder) {
                        return size > folder->size() &&
                               CompareStringOrdinal(image.data(), static_cast<int>(folder->size()),
                                                    folder->data(), static_cast<int>(folder->size()),
                                                    TRUE) == CSTR_EQUAL;
                    });
        CloseHandle(p);
    }
    CloseHandle(list);
    return found;
}
#else
// Android nie uruchamia programów z plików: gry otwierają emulatory zainstalowane w systemie.
FileResult<GameProcess> GameProcess::start(const std::filesystem::path& /*exe*/,
                                           const std::vector<std::wstring>& /*args*/,
                                           const std::filesystem::path& /*cwd*/, const EnvVars& /*env*/) {
    return std::unexpected("na tym urządzeniu nie da się uruchomić tego programu");
}

GameProcess::GameProcess(GameProcess&& other) noexcept
    : job_(std::exchange(other.job_, nullptr)),
      port_(std::exchange(other.port_, nullptr)),
      process_(std::exchange(other.process_, nullptr)),
      finished_(other.finished_) {}

GameProcess& GameProcess::operator=(GameProcess&& other) noexcept {
    std::swap(job_, other.job_);
    std::swap(port_, other.port_);
    std::swap(process_, other.process_);
    std::swap(finished_, other.finished_);
    return *this;
}

GameProcess::~GameProcess() = default;

FileResult<bool> GameProcess::wait(std::chrono::milliseconds /*timeout*/) {
    return true;
}

std::vector<std::uint32_t> GameProcess::pids() const {
    return {};
}

void GameProcess::terminate() noexcept {}

bool running_under(const std::filesystem::path& /*dir*/) {
    return false;
}
#endif

}  // namespace es::cli::infra
