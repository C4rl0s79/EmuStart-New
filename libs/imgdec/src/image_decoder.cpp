#include "es/imgdec/image_decoder.hpp"

#include "es/common/cmdline.hpp"
#include "es/common/diag.hpp"
#include "es/crypto/hash.hpp"

#include <boost/json/parse.hpp>
#include <boost/json/value.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <set>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <aclapi.h>
#include <combaseapi.h>
#include <sddl.h>
#include <userenv.h>
#include <windows.h>
#endif

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <utility>
#endif

namespace es::imgdec {

namespace {

#ifdef _WIN32
constexpr wchar_t kProfile[] = L"EmuStart.imgdec";
constexpr wchar_t kAllAppPackages[] = L"S-1-15-2-1";
#endif

#ifdef _WIN32
#endif

constexpr int kMaxSide = 16384;

constexpr std::size_t kMaxOutput = std::size_t{128} << 20U;

std::unexpected<MediaError> fail(MediaErrc code, std::string message) {
    return std::unexpected(MediaError{code, std::move(message)});
}

#ifdef _WIN32
class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE h) noexcept : h_(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = std::exchange(o.h_, nullptr);
        }
        return *this;
    }
    ~Handle() { reset(); }
    void reset() noexcept {
        if (h_ != nullptr && h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
        }
        h_ = nullptr;
    }
    [[nodiscard]] HANDLE get() const noexcept { return h_; }
    HANDLE* out() noexcept { return &h_; }
    [[nodiscard]] explicit operator bool() const noexcept {
        return h_ != nullptr && h_ != INVALID_HANDLE_VALUE;
    }

private:
    HANDLE h_ = nullptr;
};

// Profil i uprawnienia przygotowuje jeden proces naraz: równoległe CreateAppContainerProfile (także dla
// istniejącego profilu) psuło start es-imgdec w pozostałych (7-7h, 43 błędy na 96 uruchomień po cztery
// naraz).
class SetupLock {
public:
    SetupLock() : mutex_(CreateMutexW(nullptr, FALSE, L"Local\\EmuStart.imgdec.setup")) {
        const DWORD got = mutex_ ? WaitForSingleObject(mutex_.get(), 10'000) : WAIT_FAILED;
        owned_ = got == WAIT_OBJECT_0 || got == WAIT_ABANDONED;
    }
    SetupLock(const SetupLock&) = delete;
    SetupLock& operator=(const SetupLock&) = delete;
    SetupLock(SetupLock&&) = delete;
    SetupLock& operator=(SetupLock&&) = delete;
    ~SetupLock() {
        if (owned_) {
            ReleaseMutex(mutex_.get());
        }
    }

private:
    Handle mutex_;
    bool owned_ = false;
};

bool profile_exists(PSID sid) {
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(sid, &text) == 0) {
        return false;
    }
    PWSTR folder = nullptr;
    const bool found = SUCCEEDED(GetAppContainerFolderPath(text, &folder));
    CoTaskMemFree(folder);
    LocalFree(text);
    return found;
}

// SID profilu AppContainer (tworzony przy pierwszym użyciu, potem odczytywany).
struct ContainerSid {
    PSID sid = nullptr;
    ContainerSid() {
        const SetupLock lock;
        if (SUCCEEDED(DeriveAppContainerSidFromAppContainerName(kProfile, &sid)) && profile_exists(sid)) {
            return;
        }
        if (sid != nullptr) {
            FreeSid(sid);
            sid = nullptr;
        }
        HRESULT hr = CreateAppContainerProfile(kProfile, L"EmuStart imgdec",
                                               L"Dekoder grafik EmuStart bez sieci", nullptr, 0, &sid);
        if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            hr = DeriveAppContainerSidFromAppContainerName(kProfile, &sid);
        }
        if (FAILED(hr)) {
            sid = nullptr;
        }
    }
    ContainerSid(const ContainerSid&) = delete;
    ContainerSid& operator=(const ContainerSid&) = delete;
    ContainerSid(ContainerSid&&) = delete;
    ContainerSid& operator=(ContainerSid&&) = delete;
    ~ContainerSid() {
        if (sid != nullptr) {
            FreeSid(sid);
        }
    }
};

// Czy DACL ma już wpis zezwalający dla `sid` (obojętnie jakie prawa: wpis dodaje tylko ta funkcja).
bool has_allow_ace(PACL dacl, PSID sid) {
    if (dacl == nullptr) {
        return true;  // brak DACL = pełny dostęp, nic do dodania
    }
    for (DWORD i = 0; i < dacl->AceCount; ++i) {
        void* ace = nullptr;
        if (GetAce(dacl, i, &ace) == 0) {
            continue;
        }
        const auto* header = static_cast<const ACE_HEADER*>(ace);
        if (header->AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid(&static_cast<ACCESS_ALLOWED_ACE*>(ace)->SidStart, sid) != 0) {
            return true;
        }
    }
    return false;
}

// Odczyt i wykonanie dla ALL APPLICATION PACKAGES, dopisane do istniejącej DACL (decyzja użytkownika
// 2026-12-01). Błąd (np. brak WRITE_DAC w katalogu instalacji, który i tak daje ten dostęp) nie jest
// krytyczny: o tym, czy proces wystartuje, decyduje `CreateProcessW`.
void grant_app_packages(const std::filesystem::path& file) {
    PSID packages = nullptr;
    if (ConvertStringSidToSidW(kAllAppPackages, &packages) == 0) {
        return;
    }
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                              &dacl, nullptr, &sd) == ERROR_SUCCESS &&
        !has_allow_ace(dacl, packages)) {
        // Zapis tylko przy braku wpisu: inny proces może właśnie uruchamiać ten plik, a przepisanie DACL w
        // tym czasie psuło jego CreateProcessW (niestabilny test przy dwóch procesach testów, PR #23).
        EXPLICIT_ACCESS_W ea{};
        ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        ea.grfAccessMode = GRANT_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = static_cast<LPWSTR>(packages);
        PACL updated = nullptr;
        if (SetEntriesInAclW(1, &ea, dacl, &updated) == ERROR_SUCCESS) {
            std::wstring name = file.native();
            (void)SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                        nullptr, updated, nullptr);
            LocalFree(updated);
        }
    }
    if (sd != nullptr) {
        LocalFree(sd);
    }
    LocalFree(packages);
}

// Raz na proces dla każdego programu: exe i każdy *.dll obok niego.
void ensure_access(const std::filesystem::path& exe) {
    static std::mutex mu;
    static std::set<std::filesystem::path> done;
    const std::scoped_lock lock(mu);
    if (!done.insert(exe).second) {
        return;
    }
    const SetupLock setup;
    grant_app_packages(exe);
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(exe.parent_path(), ec)) {
        if (e.path().extension() == L".dll") {
            grant_app_packages(e.path());
        }
    }
}
#endif

bool is_webp(std::string_view b) {
    return b.size() >= 12 && b.substr(0, 4) == "RIFF" && b.substr(8, 4) == "WEBP";
}

}  // namespace

std::uint64_t fast_cores(std::span<const Core> cores) {
    if (cores.empty()) {
        return 0;
    }
    const auto [slow, fast] = std::ranges::minmax(cores, {}, &Core::efficiency);
    std::uint64_t mask = 0;
    for (const Core& c : cores) {
        if (slow.efficiency != fast.efficiency && c.efficiency == fast.efficiency) {
            mask |= std::uint64_t{1} << c.number;
        }
    }
    return mask;
}

#ifdef _WIN32
std::vector<Core> system_cores() {
    ULONG size = 0;
    (void)GetSystemCpuSetInformation(nullptr, 0, &size, nullptr, 0);
    std::vector<std::byte> buf(size);
    std::vector<Core> out;
    if (size == 0 || GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()),
                                                size, &size, nullptr, 0) == 0) {  // NOLINT
        return out;
    }
    for (std::size_t at = 0; at + sizeof(SYSTEM_CPU_SET_INFORMATION) <= size;) {
        SYSTEM_CPU_SET_INFORMATION one{};
        std::memcpy(&one, &buf[at], sizeof one);
        if (one.Size == 0) {
            break;
        }
        at += one.Size;
        if (one.Type != CpuSetInformation) {
            continue;
        }
        if (one.CpuSet.Group != 0) {
            return {};  // ponad 64 procesory: maska procesu obejmuje jedną grupę, wybór zostaje systemowi
        }
        out.push_back(Core{one.CpuSet.LogicalProcessorIndex, one.CpuSet.EfficiencyClass});
    }
    return out;
}

MediaResult<ProcessRun> ImageDecoder::run(std::span<const std::uint8_t> input,
                                          const std::vector<std::wstring>& args,
                                          std::chrono::milliseconds timeout, std::size_t memory_limit) {
    static const ContainerSid container;
    if (container.sid == nullptr) {
        return fail(MediaErrc::io_error, "profil AppContainer niedostępny");
    }
    ensure_access(exe_);

    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle in_r;
    Handle in_w;
    Handle out_r;
    Handle out_w;
    if (CreatePipe(in_r.out(), in_w.out(), &sa, 0) == 0 ||
        CreatePipe(out_r.out(), out_w.out(), &sa, 0) == 0 ||
        SetHandleInformation(in_w.get(), HANDLE_FLAG_INHERIT, 0) == 0 ||
        SetHandleInformation(out_r.get(), HANDLE_FLAG_INHERIT, 0) == 0) {
        return fail(MediaErrc::io_error, "potoki es-imgdec");
    }
    Handle nul(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0,
                           nullptr));
    if (!nul) {
        return fail(MediaErrc::io_error, "NUL");
    }

    SECURITY_CAPABILITIES caps{};
    caps.AppContainerSid = container.sid;  // bez capabilities: brak sieci i dostępu do plików użytkownika
    SIZE_T attr_size = 0;
    (void)InitializeProcThreadAttributeList(nullptr, 2, 0, &attr_size);
    std::vector<std::byte> attr_buf(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());  // NOLINT
    std::array<HANDLE, 3> inherit{in_r.get(), out_w.get(), nul.get()};
    if (InitializeProcThreadAttributeList(attrs, 2, 0, &attr_size) == 0) {
        return fail(MediaErrc::io_error, "atrybuty procesu");
    }
    const auto free_attrs =
        std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                        decltype(&DeleteProcThreadAttributeList)>(attrs, DeleteProcThreadAttributeList);
    if (UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof caps,
                                  nullptr, nullptr) == 0 ||
        UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  static_cast<void*>(inherit.data()), sizeof(HANDLE) * inherit.size(),
                                  nullptr, nullptr) == 0) {
        return fail(MediaErrc::io_error, "atrybuty procesu");
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_r.get();
    si.StartupInfo.hStdOutput = out_w.get();
    si.StartupInfo.hStdError = nul.get();
    si.lpAttributeList = attrs;
    std::vector<std::wstring> argv{exe_.native()};
    argv.insert(argv.end(), args.begin(), args.end());
    std::wstring cmd = common::quote_argv(argv);
    const std::wstring cwd = exe_.parent_path().native();
    PROCESS_INFORMATION pi{};
    // Animacja zajmuje wszystkie przydzielone rdzenie na kilka sekund: tylko wydajne i z niższym priorytetem.
    const bool heavy = std::ranges::find(args, L"--animated") != args.end();
    if (CreateProcessW(exe_.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW |
                           (heavy ? BELOW_NORMAL_PRIORITY_CLASS : 0),
                       nullptr, cwd.c_str(), &si.StartupInfo, &pi) == 0) {
        return fail(MediaErrc::io_error, "uruchomienie es-imgdec: błąd " + std::to_string(GetLastError()));
    }
    Handle process(pi.hProcess);
    Handle thread(pi.hThread);

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = memory_limit;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{
        JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_EXITWINDOWS |
        JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD |
        JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_WRITECLIPBOARD};
    if (!job ||
        SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits) == 0 ||
        SetInformationJobObject(job.get(), JobObjectBasicUIRestrictions, &ui, sizeof ui) == 0 ||
        AssignProcessToJobObject(job.get(), process.get()) == 0) {
        TerminateProcess(process.get(), 1);
        return fail(MediaErrc::io_error, "Job Object es-imgdec");
    }
    // Końce potoków dziecka zamknięte u nas: EOF przychodzi, gdy proces się skończy.
    in_r.reset();
    out_w.reset();
    nul.reset();
    if (heavy) {
        // Maska spoza przydziału programu jest odrzucana: wtedy zostają rdzenie wybrane przez system.
        if (const std::uint64_t mask = fast_cores(system_cores()); mask != 0) {
            (void)SetProcessAffinityMask(process.get(), static_cast<DWORD_PTR>(mask));
        }
    }
    ResumeThread(thread.get());

    ProcessRun result;
    {
        std::jthread writer([&in_w, input] {
            std::size_t off = 0;
            while (off < input.size()) {
                DWORD n = 0;
                const auto chunk = static_cast<DWORD>(std::min<std::size_t>(input.size() - off, 1U << 20U));
                if (WriteFile(in_w.get(), input.data() + off, chunk, &n, nullptr) == 0) {  // NOLINT
                    break;  // proces skończył się przed odczytem całości
                }
                off += n;
            }
            in_w.reset();
        });
        std::jthread reader([&out_r, &result, &job] {
            std::array<char, 65536> buf{};
            for (;;) {
                DWORD n = 0;
                if (ReadFile(out_r.get(), buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) == 0 ||
                    n == 0) {
                    break;
                }
                if (result.out.size() + n > kMaxOutput) {
                    result.too_large = true;  // bez czekania na limit czasu: nikt już nie czyta wyniku
                    TerminateJobObject(job.get(), 1);
                    break;
                }
                result.out.append(buf.data(), n);
            }
        });
        if (WaitForSingleObject(process.get(), static_cast<DWORD>(timeout.count())) == WAIT_TIMEOUT) {
            result.timed_out = true;
            TerminateJobObject(job.get(), 1);
            (void)WaitForSingleObject(process.get(), 5000);
        }
    }
    DWORD code = 1;
    (void)GetExitCodeProcess(process.get(), &code);
    result.exit_code = static_cast<int>(code);
    return result;
}
#else
std::vector<Core> system_cores() {
    return {};
}

namespace {

StartIsolated& isolated() {
    static StartIsolated start;
    return start;
}

class Fd {
public:
    explicit Fd(int fd) : fd_(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&&) = delete;
    Fd& operator=(Fd&&) = delete;
    ~Fd() { reset(); }
    void reset() {
        if (fd_ >= 0) {
            ::close(std::exchange(fd_, -1));
        }
    }
    [[nodiscard]] int get() const { return fd_; }

private:
    int fd_;
};

}  // namespace

void set_isolated_process(StartIsolated start) {
    isolated() = std::move(start);
}

MediaResult<ProcessRun> ImageDecoder::run(std::span<const std::uint8_t> input,
                                          const std::vector<std::wstring>& args,
                                          std::chrono::milliseconds timeout, std::size_t /*memory_limit*/) {
    std::array<int, 2> in{-1, -1};
    std::array<int, 2> out{-1, -1};
    if (!isolated() || ::pipe2(in.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        return fail(MediaErrc::io_error, "nie da się uruchomić procesu dekodera");
    }
    if (::pipe2(out.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        ::close(in[0]);
        ::close(in[1]);
        return fail(MediaErrc::io_error, "nie da się uruchomić procesu dekodera");
    }
    Fd to(in[1]);
    Fd from(out[0]);
    // Strona procesu jest blokująca: czyta i pisze zwykłym `fread` i `fwrite`.
    (void)::fcntl(in[0], F_SETFL, 0);
    (void)::fcntl(out[1], F_SETFL, 0);
    std::vector<std::string> plain;
    for (const std::wstring& a : args) {
        plain.emplace_back(a.begin(), a.end());  // tylko ASCII: liczby i nazwy wariantów
    }
    const auto stop = isolated()(in[0], out[1], plain, timeout);
    ProcessRun result;
    const auto end = std::chrono::steady_clock::now() + timeout;
    std::array<char, 65536> buf{};
    std::size_t sent = 0;
    for (;;) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            result.timed_out = true;
            break;
        }
        std::array<pollfd, 2> wait{{{from.get(), POLLIN, 0}, {to.get(), POLLOUT, 0}}};
        if (::poll(wait.data(), wait.size(), static_cast<int>(left.count())) < 0 && errno != EINTR) {
            break;
        }
        if (to.get() >= 0 && wait[1].revents != 0) {
            const ssize_t n = ::write(to.get(), input.data() + sent, input.size() - sent);
            sent += n > 0 ? static_cast<std::size_t>(n) : 0;
            if (sent == input.size() || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                to.reset();  // koniec wejścia albo proces już nie czyta
            }
        }
        if (wait[0].revents != 0) {
            const ssize_t n = ::read(from.get(), buf.data(), buf.size());
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                break;
            }
            if (n > 0 && result.out.size() + static_cast<std::size_t>(n) > kMaxOutput) {
                result.too_large = true;
                break;
            }
            result.out.append(buf.data(), n > 0 ? static_cast<std::size_t>(n) : 0);
        }
    }
    if (stop) {
        stop();
    }
    // Pierwszy bajt wysyła uruchomiony proces, zanim dotknie obrazu: bez niego winny jest system, nie obraz.
    if (!result.out.starts_with(kReady)) {
        return fail(MediaErrc::io_error, "nie da się uruchomić procesu dekodera");
    }
    result.out.erase(0, 1);
    result.exit_code = result.out.empty() ? 1 : 0;
    return result;
}
#endif

MediaResult<ReencodedImage> ImageDecoder::decode(std::span<const std::uint8_t> bytes,
                                                 const DecodeRequest& request) {
    std::vector<std::wstring> args{L"--orig-max", std::to_wstring(request.orig_max)};
    if (request.animated) {
        args.emplace_back(L"--animated");
    }
    if (!request.animated && !request.widths.empty()) {
        std::wstring list;
        for (const api::MediaVariant v : request.widths) {
            const std::string_view name = api::to_string(v);
            list += (list.empty() ? L"" : L",") + std::wstring(name.begin(), name.end());
        }
        args.insert(args.end(), {L"--variants", list});
    }
    const auto start = common::diag::Clock::now();
    auto run_result = run(bytes, args, request.timeout, request.memory_limit);
    if (!run_result) {
        return std::unexpected(run_result.error());
    }
    if (common::diag::on()) {
        common::diag::line(std::string("es-imgdec ") + (request.animated ? "animacja" : "obraz") + " do " +
                           std::to_string(request.orig_max) + " px: wejście " + std::to_string(bytes.size()) +
                           " B, wynik " + std::to_string(run_result->out.size()) + " B, " +
                           std::to_string(common::diag::ms_since(start)) + " ms, kod " +
                           std::to_string(run_result->exit_code) +
                           (run_result->timed_out ? ", przekroczony czas" : ""));
    }
    if (run_result->too_large) {
        return fail(MediaErrc::invalid, "too_large");
    }
    if (run_result->timed_out) {
        return fail(MediaErrc::invalid, "timeout");
    }
    const std::string& out = run_result->out;
    const std::size_t eol = out.find('\n');
    std::error_code ec;
    const boost::json::value head = eol == std::string::npos
                                        ? boost::json::value{}
                                        : boost::json::parse(std::string_view(out).substr(0, eol), ec);
    const auto* obj = (!ec && head.is_object()) ? &head.as_object() : nullptr;
    if (obj == nullptr) {
        return fail(MediaErrc::invalid, "internal");
    }
    if (const auto* e = obj->if_contains("error"); e != nullptr || run_result->exit_code != 0) {
        return fail(MediaErrc::invalid,
                    e != nullptr && e->is_string() ? std::string(e->as_string()) : "internal");
    }
    const auto* variants = obj->if_contains("variants");
    if (variants == nullptr || !variants->is_array()) {
        return fail(MediaErrc::invalid, "internal");
    }
    ReencodedImage img;
    img.source_sha256 = crypto::sha256(bytes);
    img.mime = "image/webp";
    img.animated = request.animated;
    std::size_t pos = eol + 1;
    for (const boost::json::value& v : variants->as_array()) {
        const auto* o = v.if_object();
        const auto num = [o](std::string_view k) -> std::int64_t {
            const auto* x = o != nullptr ? o->if_contains(k) : nullptr;
            return x != nullptr && x->is_int64() ? x->as_int64() : -1;
        };
        const auto* name = o != nullptr ? o->if_contains("name") : nullptr;
        const auto variant = name != nullptr && name->is_string()
                                 ? api::parse<api::MediaVariant>(name->as_string().c_str())
                                 : std::nullopt;
        const std::int64_t w = num("w");
        const std::int64_t h = num("h");
        const std::int64_t len = num("bytes");
        if (!variant || w < 1 || w > kMaxSide || h < 1 || h > kMaxSide || len < 1 ||
            static_cast<std::size_t>(len) > out.size() - pos) {
            return fail(MediaErrc::invalid, "internal");
        }
        const std::string_view blob = std::string_view(out).substr(pos, static_cast<std::size_t>(len));
        if (!is_webp(blob)) {
            return fail(MediaErrc::invalid, "internal");
        }
        pos += static_cast<std::size_t>(len);
        if (*variant == api::MediaVariant::orig) {
            img.w = static_cast<int>(w);
            img.h = static_cast<int>(h);
        }
        img.variants.push_back(
            ReencodedVariant{*variant, std::vector<std::uint8_t>(blob.begin(), blob.end())});
    }
    if (pos != out.size() || img.w == 0) {
        return fail(MediaErrc::invalid, "internal");
    }
    return img;
}

}  // namespace es::imgdec
