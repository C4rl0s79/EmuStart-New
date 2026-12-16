// Sesja podniesienia (5c-23, ADR 0010): potok nazwany klient ↔ `es-elevate.exe` uruchomiony raz z UAC.
#include "es/cli/app/gog_elevated.hpp"
#include "es/common/version.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"

#include <windows.h>
// po windows.h
#include <sddl.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <string>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

constexpr DWORD kConnectMs = 60'000;  // po zgodzie w UAC `es-elevate` łączy się od razu
constexpr std::wstring_view kPipePrefix = L"\\\\.\\pipe\\emustart-elevate-";

// Jawny DACL potoku sesji (5c-39): tylko SYSTEM, Administratorzy i bieżący użytkownik.
PSECURITY_DESCRIPTOR pipe_security_descriptor() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return nullptr;
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buf(size);
    const bool ok = size > 0 && GetTokenInformation(token, TokenUser, buf.data(), size, &size) != 0;
    CloseHandle(token);
    if (!ok) {
        return nullptr;
    }
    LPWSTR sid_str = nullptr;
    const auto* user = reinterpret_cast<const TOKEN_USER*>(buf.data());  // NOLINT
    if (ConvertSidToStringSidW(user->User.Sid, &sid_str) == 0 || sid_str == nullptr) {
        return nullptr;
    }
    const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + std::wstring(sid_str) + L")";
    LocalFree(sid_str);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr) ==
        0) {
        return nullptr;
    }
    return sd;
}

std::wstring wide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// Jedna operacja wejścia/wyjścia na uchwycie otwartym z `FILE_FLAG_OVERLAPPED` albo bez niego.
bool transfer(HANDLE h, void* data, DWORD size, bool write) {
    auto* p = static_cast<char*>(data);
    while (size > 0) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (ov.hEvent == nullptr) {
            return false;
        }
        DWORD n = 0;
        const BOOL started = write ? WriteFile(h, p, size, &n, &ov) : ReadFile(h, p, size, &n, &ov);
        const bool ok = (started != 0 || GetLastError() == ERROR_IO_PENDING) &&
                        GetOverlappedResult(h, &ov, &n, TRUE) != 0 && n > 0;
        CloseHandle(ov.hEvent);
        if (!ok) {
            return false;
        }
        p += n;  // NOLINT(*-pointer-arithmetic)
        size -= n;
    }
    return true;
}

bool send_frame(HANDLE h, const std::string& body) {
    if (body.size() > kMaxElevatedMessage) {
        return false;
    }
    std::array<unsigned char, 4> len{};
    for (std::size_t i = 0; i < len.size(); ++i) {
        len.at(i) = static_cast<unsigned char>((body.size() >> (8U * i)) & 0xFFU);
    }
    std::string copy = body;
    return transfer(h, len.data(), 4, true) &&
           (copy.empty() || transfer(h, copy.data(), static_cast<DWORD>(copy.size()), true));
}

std::optional<std::string> read_frame(HANDLE h) {
    std::array<unsigned char, 4> len{};
    if (!transfer(h, len.data(), 4, false)) {
        return std::nullopt;
    }
    std::size_t size = 0;
    for (std::size_t i = 0; i < len.size(); ++i) {
        size |= static_cast<std::size_t>(len.at(i)) << (8U * i);
    }
    if (size > kMaxElevatedMessage) {
        return std::nullopt;
    }
    std::string body(size, '\0');
    if (size > 0 && !transfer(h, body.data(), static_cast<DWORD>(size), false)) {
        return std::nullopt;
    }
    return body;
}

fs::path module_path() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) {
            return {};
        }
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::optional<fs::path> process_image(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p == nullptr) {
        return std::nullopt;
    }
    std::wstring buf(32768, L'\0');
    DWORD n = static_cast<DWORD>(buf.size());
    const BOOL ok = QueryFullProcessImageNameW(p, 0, buf.data(), &n);
    CloseHandle(p);
    if (ok == 0) {
        return std::nullopt;
    }
    buf.resize(n);
    return fs::path(buf);
}

bool same_file(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

}  // namespace

std::optional<std::string> new_pipe_token() {
    auto bytes = crypto::random_bytes(16);
    if (!bytes) {
        return std::nullopt;
    }
    return crypto::to_hex(*bytes);
}

bool valid_pipe_token(std::wstring_view s) {
    return s.size() == 32 && std::ranges::all_of(s, [](wchar_t c) {
               return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
           });
}

std::unique_ptr<ElevatedSession> ElevatedSession::open(const fs::path& helper) {
    std::unique_ptr<ElevatedSession> s(new ElevatedSession());
    auto token = new_pipe_token();
    if (!token) {
        s->failure_ = "losowa nazwa potoku";
        return s;
    }
    const std::wstring name = std::wstring(kPipePrefix) + wide(*token);
    PSECURITY_DESCRIPTOR sd = pipe_security_descriptor();
    if (sd == nullptr) {
        s->failure_ = "zabezpieczenie potoku sesji";
        return s;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE pipe = CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0,
        &sa);
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        s->failure_ = "potok sesji nie powstał";
        return s;
    }
    s->pipe_ = pipe;
    const std::wstring args =
        L"--pipe " + wide(*token) + L" --parent " + std::to_wstring(GetCurrentProcessId());
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    const std::wstring file = helper.wstring();
    sei.lpFile = file.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei) == 0 || sei.hProcess == nullptr) {
        const DWORD e = GetLastError();
        if (e == ERROR_CANCELLED) {
            s->state_ = State::declined;
        } else {
            s->failure_ = "Windows nie uruchomił es-elevate: kod " + std::to_string(e);
        }
        return s;
    }
    s->process_ = sei.hProcess;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool connected = ConnectNamedPipe(pipe, &ov) != 0 || GetLastError() == ERROR_PIPE_CONNECTED;
    if (!connected && GetLastError() == ERROR_IO_PENDING) {
        const std::array<HANDLE, 2> wait{ov.hEvent, sei.hProcess};
        const DWORD w = WaitForMultipleObjects(2, wait.data(), FALSE, kConnectMs);
        DWORD n = 0;
        connected = w == WAIT_OBJECT_0 && GetOverlappedResult(pipe, &ov, &n, FALSE) != 0;
        if (!connected) {
            CancelIoEx(pipe, &ov);
            GetOverlappedResult(pipe, &ov, &n, TRUE);
        }
    }
    CloseHandle(ov.hEvent);
    // Po drugiej stronie musi być uruchomiony przed chwilą `es-elevate`, nie inny program.
    ULONG client_pid = 0;
    if (!connected || GetNamedPipeClientProcessId(pipe, &client_pid) == 0 ||
        client_pid != GetProcessId(sei.hProcess)) {
        DWORD code = STILL_ACTIVE;
        GetExitCodeProcess(sei.hProcess, &code);  // 2 argumenty, 3 potok, 4 nie ten klient, 5 katalog Windows
        s->failure_ = "es-elevate nie połączył się z klientem" +
                      (code == STILL_ACTIVE ? std::string() : ": kod " + std::to_string(code));
        return s;
    }
    s->state_ = State::active;
    return s;
}

ElevatedSession::~ElevatedSession() {
    if (pipe_ != nullptr) {
        CloseHandle(pipe_);  // `es-elevate` kończy się po zamknięciu potoku
    }
    if (process_ != nullptr) {
        WaitForSingleObject(process_, 5000);
        CloseHandle(process_);
    }
}

std::optional<std::string> ElevatedSession::call(const std::string& request) {
    if (state_ != State::active || !send_frame(pipe_, request)) {
        state_ = state_ == State::active ? State::failed : state_;
        return std::nullopt;
    }
    auto reply = read_frame(pipe_);
    if (!reply) {
        state_ = State::failed;
        failure_ = "es-elevate przerwał połączenie";
    }
    return reply;
}

RedistOutcome ElevatedSession::run_redist(std::string_view id) {
    if (state_ == State::declined) {
        return {RedistOutcome::Kind::declined, 0, "odmowa w oknie UAC"};
    }
    auto reply = call(encode_redist_request(id));
    return reply ? decode_redist_reply(*reply)
                 : RedistOutcome{RedistOutcome::Kind::failed, 0, "sesja podniesienia: " + failure_};
}

ClientResult<ElevatedRun> ElevatedSession::run_admin(const AdminOp& op) {
    if (state_ == State::declined) {
        return ElevatedRun{};  // odmowa: jak odrzucone okno UAC
    }
    auto reply = call(encode_admin_request(op));
    if (!reply) {
        return std::unexpected(ClientError{ClientErrc::disk, "sesja podniesienia: " + failure_});
    }
    return decode_reg_reply(*reply);
}

ClientResult<ElevatedRun> ElevatedSession::run_sdb(const fs::path& file, const std::string& guid,
                                                   bool remove) {
    if (state_ == State::declined) {
        return ElevatedRun{};  // odmowa: jak odrzucone okno UAC
    }
    auto reply = call(encode_sdb_request(file, guid, remove));
    if (!reply) {
        return std::unexpected(ClientError{ClientErrc::disk, "sesja podniesienia: " + failure_});
    }
    return decode_reg_reply(*reply);
}

ClientResult<ElevatedRun> ElevatedSession::import_reg(const std::vector<RegValue>& values, bool remove,
                                                      const std::vector<RegValue>& drop_keys) {
    if (state_ == State::declined) {
        return ElevatedRun{};  // odmowa: jak odrzucone okno UAC
    }
    auto reply = call(encode_reg_request(values, remove, drop_keys));
    if (!reply) {
        return std::unexpected(ClientError{ClientErrc::disk, "sesja podniesienia: " + failure_});
    }
    return decode_reg_reply(*reply);
}

int elevated_main(int argc, wchar_t** argv) {
    std::wstring token;
    DWORD parent = 0;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view a = argv[i];  // NOLINT(*-pointer-arithmetic)
        if (a == L"--version") {
            std::cout << "es-elevate " << common::kVersion << '\n';
            return 0;
        }
        if (a == L"--pipe" && i + 1 < argc) {
            token = argv[++i];  // NOLINT(*-pointer-arithmetic)
        } else if (a == L"--parent" && i + 1 < argc) {
            parent =
                static_cast<DWORD>(std::wcstoul(argv[++i], nullptr, 10));  // NOLINT(*-pointer-arithmetic)
        }
    }
    if (!valid_pipe_token(token) || parent == 0) {
        return 2;
    }
    const fs::path self = module_path();
    const fs::path root = self.parent_path();
    // SECURITY_IDENTIFICATION: serwer potoku nie może podszyć się pod token z podniesieniem.
    const std::wstring name = std::wstring(kPipePrefix) + token;
    HANDLE pipe =
        CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        return 3;
    }
    ULONG server = 0;
    const auto image = process_image(parent);
    if (GetNamedPipeServerProcessId(pipe, &server) == 0 || server != parent || !image ||
        !same_file(*image, root / "es-client.exe")) {
        CloseHandle(pipe);
        return 4;  // potok nie należy do klienta EmuStart z tego katalogu
    }
    ElevatedHandlers handlers;
    handlers.redist_root = root / "redist";
    handlers.redist = run_redist_checked;
    // Plik `.reg` w `%SystemRoot%\Temp`, nie w folderze klienta: folder zapisywalny przez użytkownika można
    // zamienić na dowiązanie do katalogu systemowego (zapis z podniesieniem w dowolne miejsce). Bez dziennika
    // z tego samego powodu — dziennik finalizacji prowadzi klient.
    std::array<wchar_t, MAX_PATH> win{};
    const UINT wl = GetSystemWindowsDirectoryW(win.data(), MAX_PATH);
    if (wl == 0 || wl >= MAX_PATH) {
        CloseHandle(pipe);
        return 5;
    }
    const fs::path tmp = fs::path(std::wstring(win.data(), wl)) / "Temp";
    handlers.reg = [&tmp](const std::vector<RegValue>& values, bool remove,
                          const std::vector<RegValue>& keys) {
        return import_reg_file(tmp, values, remove, keys, run_elevated);
    };
    handlers.admin = [](const AdminOp& op) { return run_admin_op(op, run_elevated_in); };
    handlers.sdb = [](const fs::path& file, const std::string& guid, bool remove) {
        return run_sdbinst(file, guid, remove, run_elevated);
    };
    while (auto request = read_frame(pipe)) {
        if (!send_frame(pipe, handle_elevated_request(*request, handlers))) {
            break;
        }
    }
    CloseHandle(pipe);
    return 0;
}

}  // namespace es::cli::app
