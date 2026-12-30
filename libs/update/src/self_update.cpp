#include "es/update/self_update.hpp"

#include "es/common/cmdline.hpp"
#include "es/common/path.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include "es/storage/atomic_file.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

namespace es::update {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kStaged = "staged";  // pliki programu nietknięte
constexpr std::string_view kSwap = "swap";      // kopie kompletne, pliki w trakcie podmiany
constexpr std::string_view kTrial = "trial";    // nowa wersja na miejscu, bez potwierdzenia

struct State {
    std::string phase;
    std::string version;
};

std::string read_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

#ifdef _WIN32
bool flush_file(const fs::path& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
}

bool replace_file(const fs::path& from, const fs::path& to) {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool copy_over(const fs::path& from, const fs::path& to) {
    return CopyFileW(from.c_str(), to.c_str(), FALSE) != 0;
}
#else
using storage::flush_file;

bool replace_file(const fs::path& from, const fs::path& to) {
    return ::rename(from.c_str(), to.c_str()) == 0;
}

bool copy_over(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    return fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
}
#endif

// Świeżo zamknięty program albo skaner antywirusowy trzyma plik jeszcze przez chwilę.
bool replace_patiently(const fs::path& from, const fs::path& to) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!replace_file(from, to)) {
#ifdef _WIN32
        const DWORD e = GetLastError();
        const bool taken = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION;
#else
        const bool taken = false;
#endif
        if (!taken || std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return true;
}

bool write_durable(const fs::path& file, std::string_view text) {
    fs::path tmp = file;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out.flush()) {
            return false;
        }
    }
    return flush_file(tmp) && replace_file(tmp, file);
}

bool copy_durable(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (ec || !copy_over(from, to)) {
        return false;
    }
#ifdef _WIN32
    SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
    return flush_file(to);
}

// Jedyny ślad po launcherze, który nie ma okna.
void note(const Installation& in, const std::string& text) {
    std::ofstream out(in.dir / "log.txt", std::ios::binary | std::ios::app);
    out << std::format("{:%Y-%m-%d %H:%M:%S}Z ",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))
        << text << '\n';
}

State read_state(const Installation& in) {
    const std::string s = read_text(in.dir / "state");
    const std::size_t space = s.find(' ');
    return space == std::string::npos ? State{} : State{s.substr(0, space), s.substr(space + 1)};
}

bool write_state(const Installation& in, std::string_view phase, std::string_view version) {
    return write_durable(in.dir / "state", std::string(phase) + " " + std::string(version));
}

bool same_file(const fs::path& a, const fs::path& b) {
    std::ifstream x(a, std::ios::binary);
    std::ifstream y(b, std::ios::binary);
    std::vector<char> p(std::size_t{1} << 20U);
    std::vector<char> q(p.size());
    while (x && y) {
        x.read(p.data(), static_cast<std::streamsize>(p.size()));
        y.read(q.data(), static_cast<std::streamsize>(q.size()));
        if (x.bad() || y.bad() || x.gcount() != y.gcount() ||
            std::string_view(p.data(), static_cast<std::size_t>(x.gcount())) !=
                std::string_view(q.data(), static_cast<std::size_t>(y.gcount()))) {
            return false;
        }
    }
    return x.eof() && y.eof();
}

// Pliki wydania różne od obecnych; program na końcu, żeby do ostatniej chwili działała stara wersja.
Result<std::vector<fs::path>> changed_files(const Installation& in) {
    const fs::path fresh = in.dir / "new";
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(fresh, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file()) {
            fs::path rel = it->path().lexically_relative(fresh);
            if (!same_file(it->path(), in.root / rel)) {
                out.push_back(std::move(rel));
            }
        }
    }
    if (ec) {
        return std::unexpected("odczyt nowej wersji: " + std::to_string(ec.value()));
    }
    std::ranges::stable_partition(out, [&in](const fs::path& p) { return p != fs::path(in.exe); });
    return out;
}

bool prepare(const Installation& in, const std::vector<fs::path>& files) {
    const fs::path old = in.dir / "old";
    std::error_code ec;
    fs::remove_all(old, ec);
    std::string list;
    for (const fs::path& rel : files) {
        list += common::utf8_of(rel) + "\n";
        if (!flush_file(in.dir / "new" / rel) ||
            (fs::exists(in.root / rel, ec) && !copy_durable(in.root / rel, old / "files" / rel))) {
            return false;
        }
    }
    for (const fs::path& file : in.data) {
        if (fs::exists(file, ec) && !copy_durable(file, old / "data" / file.filename())) {
            return false;
        }
    }
    return write_durable(in.dir / "files", list);
}

void clean(const Installation& in) {
    std::error_code ec;
    fs::remove(in.dir / "state", ec);  // pierwszy: reszta bez niego nic nie znaczy
    for (const char* name : {"new", "old", "files", "ok", "tried"}) {
        fs::remove_all(in.dir / name, ec);
    }
}

bool restore(const fs::path& copy, const fs::path& to) {
    fs::path tmp = to;
    tmp += L".es-old";
    return copy_durable(copy, tmp) && replace_patiently(tmp, to);
}

UpdateOutcome roll_back(const Installation& in, const std::string& version) {
    const fs::path old = in.dir / "old";
    // Od tej chwili każde przerwanie kończy się ponownym cofnięciem.
    bool ok = write_state(in, kSwap, version);
    std::error_code ec;
    std::ifstream list(in.dir / "files", std::ios::binary);
    for (std::string line; std::getline(list, line);) {
        const fs::path rel = common::path_of(line);
        if (fs::exists(old / "files" / rel, ec)) {
            // Niepodmieniony plik może trzymać inny program z tego folderu: nie ma czego przywracać.
            if (!same_file(old / "files" / rel, in.root / rel) &&
                !restore(old / "files" / rel, in.root / rel)) {
                note(in, "nie da się przywrócić pliku " + line);
                ok = false;
            }
        } else {
            fs::remove(in.root / rel, ec);
        }
    }
    list.close();
    if (!in.data.empty() && fs::exists(old / "data" / in.data.front().filename(), ec)) {
        for (const fs::path& file : in.data) {
            const fs::path copy = old / "data" / file.filename();
            if (fs::exists(copy, ec)) {
                ok = restore(copy, file) && ok;
            } else {
                fs::remove(file, ec);
                ok = !fs::exists(file, ec) && ok;
            }
        }
    }
    if (!ok) {
        return UpdateOutcome::incomplete;
    }
    note(in, "wróciła poprzednia wersja zamiast " + version);
    (void)write_durable(in.dir / "failed", version);
    clean(in);
    return UpdateOutcome::restored;
}

}  // namespace

Installation client_at(const fs::path& root) {
    const fs::path data = root / "data";
    return {root,
            L"es-client.exe",
            root / "update",
            data / "client.lock",
            root / "es-update.lock",
            {data / "client.sqlite", data / "client.sqlite-wal", data / "client.sqlite-shm"}};
}

Installation server_at(const fs::path& root) {
    return {root, L"es-server.exe", root / "server-update", root / "es-server.lock", root / "es-update.lock",
            {}};
}

#ifdef _WIN32
Result<void> start_program(const fs::path& exe, const std::vector<std::wstring>& args, const fs::path& cwd) {
    std::vector<std::wstring> argv{exe.wstring()};
    argv.insert(argv.end(), args.begin(), args.end());
    std::wstring line = common::quote_argv(argv);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, cwd.c_str(), &si,
                       &pi) == 0) {
        return std::unexpected("nie da się uruchomić " + common::utf8_of(exe.filename()) + " (kod " +
                               std::to_string(GetLastError()) + ")");
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return {};
}

std::optional<FileLock> FileLock::take(const fs::path& file, bool* busy) {
    HANDLE h =
        CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        return FileLock(h);
    }
    if (busy != nullptr) {
        const DWORD e = GetLastError();
        *busy = e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED;
    }
    return std::nullopt;
}

std::optional<FileLock> FileLock::share(const fs::path& file) {
    // Bez usuwania przy zamknięciu: pierwszy zamknięty program zabrałby plik pozostałym.
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    return h == INVALID_HANDLE_VALUE ? std::nullopt : std::optional(FileLock(h));
}

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

FileLock::~FileLock() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

#else

// Android nie uruchamia programów z plików; aktualizację aplikacji instaluje system.
Result<void> start_program(const fs::path& exe, const std::vector<std::wstring>& /*args*/,
                           const fs::path& /*cwd*/) {
    return std::unexpected("nie da się uruchomić " + common::utf8_of(exe.filename()) + " na tym urządzeniu");
}

namespace {

std::intptr_t lock_file(const fs::path& file, int how, bool* busy) {
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -1;
    }
    if (::flock(fd, how | LOCK_NB) != 0) {
        if (busy != nullptr) {
            *busy = errno == EWOULDBLOCK;
        }
        ::close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

// Uchwyt = deskryptor + 1, żeby zero znaczyło „brak”.
std::optional<FileLock> FileLock::take(const fs::path& file, bool* busy) {
    const auto fd = lock_file(file, LOCK_EX, busy);
    return fd < 0 ? std::nullopt : std::optional(FileLock(reinterpret_cast<void*>(fd + 1)));  // NOLINT
}

std::optional<FileLock> FileLock::share(const fs::path& file) {
    const auto fd = lock_file(file, LOCK_SH, nullptr);
    return fd < 0 ? std::nullopt : std::optional(FileLock(reinterpret_cast<void*>(fd + 1)));  // NOLINT
}

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

FileLock::~FileLock() {
    if (handle_ != nullptr) {
        ::close(static_cast<int>(reinterpret_cast<std::intptr_t>(handle_) - 1));  // NOLINT
    }
}

#endif

Result<void> begin_update(const Installation& in, std::string_view version,
                          const std::vector<std::wstring>& program_args) {
    if (const State state = read_state(in); state.phase == kSwap || state.phase == kTrial) {
        return std::unexpected("poprzednia aktualizacja nie jest dokończona; uruchom program ponownie");
    }
    const fs::path run = in.dir / "run";
    std::error_code ec;
    fs::remove_all(run, ec);
    fs::create_directories(run, ec);
    // Launcher podmienia też siebie i biblioteki, więc działa z kopii.
    bool copied = copy_over(in.root / "es-launcher.exe", run / "es-launcher.exe");
    for (fs::directory_iterator it(in.root, ec), end; copied && !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        if (name.ends_with(L".dll") && (name.starts_with(L"msvcp140") || name.starts_with(L"vcruntime140"))) {
            copied = copy_over(it->path(), run / name);
        }
    }
    if (!copied || ec) {
        return std::unexpected("nie da się przygotować programu podmieniającego pliki");
    }
    // Czas odróżnia kopię bazy zrobioną przez nową wersję od starszych.
    const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    if (!write_state(in, kStaged,
                     std::string(version) + " " + std::to_string(now.time_since_epoch().count()))) {
        return std::unexpected("nie da się zapisać stanu aktualizacji");
    }
    std::vector<std::wstring> args{L"--apply"};
    args.insert(args.end(), program_args.begin(), program_args.end());
    return start_program(run / "es-launcher.exe", args, run);
}

UpdateOutcome apply_update(const Installation& in, const std::function<bool()>& trial) {
    const State state = read_state(in);
    if (state.phase != kStaged) {
        return UpdateOutcome::restored;
    }
    const auto files = changed_files(in);
    if (!files || !prepare(in, *files) || !write_state(in, kSwap, state.version)) {
        note(in, "nie da się przygotować podmiany na " + state.version);
        (void)write_durable(in.dir / "failed", state.version);
        clean(in);
        return UpdateOutcome::restored;
    }
    std::error_code ec;
    bool ok = true;
    for (const fs::path& rel : *files) {
        fs::create_directories((in.root / rel).parent_path(), ec);
        if (!replace_patiently(in.dir / "new" / rel, in.root / rel)) {
            note(in, "plik zajęty: " + common::utf8_of(rel));
            ok = false;
            break;
        }
    }
    // Potwierdzenie z poprzedniej aktualizacji nie może zaliczyć tej próby.
    for (const char* name : {"ok", "tried"}) {
        fs::remove(in.dir / name, ec);
        ok = !fs::exists(in.dir / name, ec) && ok;
    }
    if (ok && write_state(in, kTrial, state.version) && trial()) {
        clean(in);
        return UpdateOutcome::installed;
    }
    return roll_back(in, state.version);
}

UpdateOutcome recover_update(const Installation& in) {
    const State state = read_state(in);
    return state.phase == kSwap || state.phase == kTrial ? roll_back(in, state.version)
                                                         : UpdateOutcome::restored;
}

bool start_recovery(const Installation& in, const std::vector<std::wstring>& args) {
    const std::string phase = read_state(in).phase;
    if (phase != kSwap && phase != kTrial) {
        return false;
    }
    const fs::path run = in.dir / "run";
    std::vector<std::wstring> out{L"--recover"};
    out.insert(out.end(), args.begin(), args.end());
    return start_program(run / "es-launcher.exe", out, run).has_value();
}

bool may_start(const Installation& in, const std::vector<std::wstring>& args) {
    if (std::ranges::find(args, kPostUpdateArg) != args.end()) {
        return true;
    }
    const State state = read_state(in);
    if (state.phase.empty()) {
        return true;
    }
    if (!FileLock::take(in.update_lock)) {
        return false;
    }
    if (state.phase == kTrial && update_confirmed(in)) {  // sprzątanie przerwane po potwierdzeniu
        clean(in);
        return true;
    }
    if (state.phase == kTrial) {
        // Próbę przerwał np. zanik prądu: jeszcze jedna, a bez potwierdzenia wraca poprzednia wersja.
        const fs::path tried = in.dir / "tried";
        std::error_code ec;
        if (!fs::exists(tried, ec)) {
            (void)write_durable(tried, "1");
            return true;
        }
    }
    return !start_recovery(in, args);
}

void confirm_update(const Installation& in) {
    if (read_state(in).phase != kTrial) {
        return;
    }
    (void)write_durable(in.dir / "ok", "ok");
    if (const auto lock = FileLock::take(in.update_lock)) {  // launcher już nie działa (np. zanik prądu)
        clean(in);
    }
}

bool update_confirmed(const Installation& in) {
    std::error_code ec;
    return fs::exists(in.dir / "ok", ec);
}

bool update_pending(const Installation& in) {
    return !read_state(in).phase.empty();
}

bool in_trial(const Installation& in) {
    return read_state(in).phase == kTrial;
}

void abandon_update(const Installation& in) {
    if (const State state = read_state(in); state.phase == kStaged) {
        (void)write_durable(in.dir / "failed", state.version);
        clean(in);
    }
}

void mark_failed(const Installation& in, std::string_view version) {
    (void)write_durable(in.dir / "failed", version);
}

std::optional<FailedUpdate> failed_update(const Installation& in) {
    const std::string text = read_text(in.dir / "failed");
    if (text.empty()) {
        return std::nullopt;
    }
    const std::size_t space = text.find(' ');
    FailedUpdate out{text.substr(0, space), 0};
    if (space != std::string::npos) {
        std::from_chars(text.data() + space + 1, text.data() + text.size(), out.started_ms);
    }
    return out;
}

void forget_failed_update(const Installation& in) {
    std::error_code ec;
    fs::remove(in.dir / "failed", ec);
}

}  // namespace es::update
