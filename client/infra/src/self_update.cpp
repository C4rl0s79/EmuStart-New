#include "es/cli/infra/self_update.hpp"

#include "es/cli/infra/process.hpp"
#include "es/common/path.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

namespace es::cli::infra {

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

// Świeżo zamknięty program albo skaner antywirusowy trzyma plik jeszcze przez chwilę.
bool replace_patiently(const fs::path& from, const fs::path& to) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!replace_file(from, to)) {
        const DWORD e = GetLastError();
        if ((e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) ||
            std::chrono::steady_clock::now() > end) {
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
    if (ec || CopyFileW(from.c_str(), to.c_str(), FALSE) == 0) {
        return false;
    }
    SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL);
    return flush_file(to);
}

State read_state(const fs::path& root) {
    const std::string s = read_text(update_dir(root) / "state");
    const std::size_t space = s.find(' ');
    return space == std::string::npos ? State{} : State{s.substr(0, space), s.substr(space + 1)};
}

bool write_state(const fs::path& root, std::string_view phase, std::string_view version) {
    return write_durable(update_dir(root) / "state", std::string(phase) + " " + std::string(version));
}

bool same_file(const fs::path& a, const fs::path& b) {
    const auto size = size_of(a);
    if (!size || size != size_of(b)) {
        return false;
    }
    const auto x = sha256_file(a);
    const auto y = sha256_file(b);
    return x && y && *x == *y;
}

std::vector<fs::path> database_files(const fs::path& root) {
    const fs::path data = root / "data";
    return {data / "client.sqlite", data / "client.sqlite-wal", data / "client.sqlite-shm"};
}

// Pliki wydania różne od obecnych; program na końcu, żeby do ostatniej chwili działała stara wersja.
FileResult<std::vector<fs::path>> changed_files(const fs::path& root) {
    const fs::path fresh = update_dir(root) / "new";
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(fresh, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file()) {
            fs::path rel = it->path().lexically_relative(fresh);
            if (!same_file(it->path(), root / rel)) {
                out.push_back(std::move(rel));
            }
        }
    }
    if (ec) {
        return std::unexpected("odczyt nowej wersji: " + std::to_string(ec.value()));
    }
    std::ranges::stable_partition(out, [](const fs::path& p) { return p != "es-client.exe"; });
    return out;
}

bool prepare(const fs::path& root, const std::vector<fs::path>& files) {
    const fs::path old = update_dir(root) / "old";
    std::error_code ec;
    fs::remove_all(old, ec);
    std::string list;
    for (const fs::path& rel : files) {
        list += common::utf8_of(rel) + "\n";
        if (!flush_file(update_dir(root) / "new" / rel) ||
            (fs::exists(root / rel, ec) && !copy_durable(root / rel, old / "files" / rel))) {
            return false;
        }
    }
    for (const fs::path& file : database_files(root)) {
        if (fs::exists(file, ec) && !copy_durable(file, old / "data" / file.filename())) {
            return false;
        }
    }
    return write_durable(update_dir(root) / "files", list);
}

void clean(const fs::path& root) {
    std::error_code ec;
    fs::remove(update_dir(root) / "state", ec);  // pierwszy: reszta bez niego nic nie znaczy
    for (const char* name : {"new", "old", "files", "ok", "tried"}) {
        fs::remove_all(update_dir(root) / name, ec);
    }
}

bool restore(const fs::path& copy, const fs::path& to) {
    fs::path tmp = to;
    tmp += L".es-old";
    return copy_durable(copy, tmp) && replace_patiently(tmp, to);
}

UpdateOutcome roll_back(const fs::path& root, const std::string& version) {
    const fs::path old = update_dir(root) / "old";
    // Od tej chwili każde przerwanie kończy się ponownym cofnięciem.
    bool ok = write_state(root, kSwap, version);
    std::error_code ec;
    std::ifstream list(update_dir(root) / "files", std::ios::binary);
    for (std::string line; std::getline(list, line);) {
        const fs::path rel = common::path_of(line);
        if (fs::exists(old / "files" / rel, ec)) {
            ok = restore(old / "files" / rel, root / rel) && ok;
        } else {
            fs::remove(root / rel, ec);
        }
    }
    list.close();
    if (fs::exists(old / "data" / "client.sqlite", ec)) {
        for (const fs::path& file : database_files(root)) {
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
    (void)write_durable(update_dir(root) / "failed", version);
    clean(root);
    return UpdateOutcome::restored;
}

}  // namespace

fs::path update_dir(const fs::path& root) {
    return root / "update";
}

std::optional<FileLock> FileLock::take(const fs::path& root, Kind kind, bool* busy) {
    const wchar_t* name = kind == Kind::client ? L"client.lock" : L"update.lock";
    HANDLE h = CreateFileW((root / "data" / name).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        return FileLock(h);
    }
    if (busy != nullptr) {
        const DWORD e = GetLastError();
        *busy = e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED;
    }
    return std::nullopt;
}

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

FileLock::~FileLock() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

FileResult<void> begin_update(const fs::path& root, std::string_view version,
                              const std::vector<std::wstring>& client_args) {
    if (const State state = read_state(root); state.phase == kSwap || state.phase == kTrial) {
        return std::unexpected("poprzednia aktualizacja nie jest dokończona; uruchom program ponownie");
    }
    const fs::path run = update_dir(root) / "run";
    std::error_code ec;
    fs::remove_all(run, ec);
    fs::create_directories(run, ec);
    // Launcher podmienia też siebie i biblioteki, więc działa z kopii.
    bool copied =
        CopyFileW((root / "es-launcher.exe").c_str(), (run / "es-launcher.exe").c_str(), FALSE) != 0;
    for (fs::directory_iterator it(root, ec), end; copied && !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        if (name.ends_with(L".dll") && (name.starts_with(L"msvcp140") || name.starts_with(L"vcruntime140"))) {
            copied = CopyFileW(it->path().c_str(), (run / name).c_str(), FALSE) != 0;
        }
    }
    if (!copied || ec) {
        return std::unexpected("nie da się przygotować programu podmieniającego pliki");
    }
    if (!write_state(root, kStaged, version)) {
        return std::unexpected("nie da się zapisać stanu aktualizacji");
    }
    std::vector<std::wstring> args{L"--apply"};
    args.insert(args.end(), client_args.begin(), client_args.end());
    auto started = GameProcess::start(run / "es-launcher.exe", args, run);
    if (!started) {
        return std::unexpected(started.error());
    }
    return {};
}

UpdateOutcome apply_update(const fs::path& root, const std::function<bool()>& trial) {
    const State state = read_state(root);
    if (state.phase != kStaged) {
        return UpdateOutcome::restored;
    }
    const auto files = changed_files(root);
    if (!files || !prepare(root, *files) || !write_state(root, kSwap, state.version)) {
        (void)write_durable(update_dir(root) / "failed", state.version);
        clean(root);
        return UpdateOutcome::restored;
    }
    std::error_code ec;
    bool ok = true;
    for (const fs::path& rel : *files) {
        fs::create_directories((root / rel).parent_path(), ec);
        if (!replace_patiently(update_dir(root) / "new" / rel, root / rel)) {
            ok = false;
            break;
        }
    }
    // Potwierdzenie z poprzedniej aktualizacji nie może zaliczyć tej próby.
    for (const char* name : {"ok", "tried"}) {
        fs::remove(update_dir(root) / name, ec);
        ok = !fs::exists(update_dir(root) / name, ec) && ok;
    }
    if (ok && write_state(root, kTrial, state.version) && trial()) {
        clean(root);
        return UpdateOutcome::installed;
    }
    return roll_back(root, state.version);
}

UpdateOutcome recover_update(const fs::path& root) {
    const State state = read_state(root);
    return state.phase == kSwap || state.phase == kTrial ? roll_back(root, state.version)
                                                         : UpdateOutcome::restored;
}

bool start_recovery(const fs::path& root, const std::vector<std::wstring>& args) {
    const std::string phase = read_state(root).phase;
    if (phase != kSwap && phase != kTrial) {
        return false;
    }
    const fs::path run = update_dir(root) / "run";
    std::vector<std::wstring> out{L"--recover"};
    out.insert(out.end(), args.begin(), args.end());
    return GameProcess::start(run / "es-launcher.exe", out, run).has_value();
}

bool may_start(const fs::path& root, const std::vector<std::wstring>& args) {
    if (std::ranges::find(args, kPostUpdateArg) != args.end()) {
        return true;
    }
    const State state = read_state(root);
    if (state.phase.empty()) {
        return true;
    }
    if (!FileLock::take(root, FileLock::Kind::update)) {
        return false;
    }
    if (state.phase == kTrial) {
        // Próbę przerwał np. zanik prądu: jeszcze jedna, a bez potwierdzenia wraca poprzednia wersja.
        const fs::path tried = update_dir(root) / "tried";
        std::error_code ec;
        if (!fs::exists(tried, ec)) {
            (void)write_durable(tried, "1");
            return true;
        }
    }
    return !start_recovery(root, args);
}

void confirm_update(const fs::path& root) {
    if (read_state(root).phase != kTrial) {
        return;
    }
    (void)write_durable(update_dir(root) / "ok", "ok");
    if (const auto lock =
            FileLock::take(root, FileLock::Kind::update)) {  // launcher już nie działa (np. zanik prądu)
        clean(root);
    }
}

bool update_confirmed(const fs::path& root) {
    std::error_code ec;
    return fs::exists(update_dir(root) / "ok", ec);
}

std::optional<std::string> take_failed_update(const fs::path& root) {
    const fs::path file = update_dir(root) / "failed";
    std::string version = read_text(file);
    std::error_code ec;
    fs::remove(file, ec);
    return version.empty() ? std::nullopt : std::optional(std::move(version));
}

}  // namespace es::cli::infra
