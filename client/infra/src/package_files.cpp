#include "es/cli/infra/package_files.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include "es/storage/atomic_file.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

#include <array>
#include <atomic>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>

namespace es::cli::infra {

namespace {

std::unexpected<std::string> win_fail(std::string what) {
#ifdef _WIN32
    const int code = static_cast<int>(GetLastError());
#else
    const int code = errno;
#endif
    return std::unexpected(std::move(what) + ": " + std::system_category().message(code));
}

}  // namespace

#ifdef _WIN32
std::optional<std::uint64_t> size_of(const std::filesystem::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) == 0) {
        return std::nullopt;
    }
    return (std::uint64_t{a.nFileSizeHigh} << 32U) | a.nFileSizeLow;
}

FileResult<OffsetFile> OffsetFile::create(const std::filesystem::path& file) {
    HANDLE h =
        CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return win_fail("nie można utworzyć pliku " + common::utf8_of(file.filename()));
    }
    return OffsetFile(h);
}

FileResult<OffsetFile> OffsetFile::open_existing(const std::filesystem::path& file) {
    // Odczyt współdzielony: wznowienie sprawdza chunki z bitmapy, czytając ten sam plik.
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return win_fail("nie można otworzyć pliku " + common::utf8_of(file.filename()));
    }
    OffsetFile out(h);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(h, &info) == 0 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
        info.nNumberOfLinks != 1) {  // dowiązanie twarde: zapis trafiłby też do pliku spoza pakietu
        return std::unexpected("plik " + common::utf8_of(file.filename()) + " nie jest zwykłym plikiem");
    }
    return out;
}

OffsetFile::OffsetFile(OffsetFile&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

OffsetFile& OffsetFile::operator=(OffsetFile&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

OffsetFile::~OffsetFile() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

FileResult<void> OffsetFile::write_at(std::uint64_t offset, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFU);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32U);
        const DWORD want =
            bytes.size() > (DWORD{1} << 30U) ? (DWORD{1} << 30U) : static_cast<DWORD>(bytes.size());
        DWORD written = 0;
        if (WriteFile(handle_, bytes.data(), want, &written, &ov) == 0 || written == 0) {
            return win_fail("zapis pliku");
        }
        offset += written;
        bytes = bytes.subspan(written);
    }
    return {};
}

FileResult<void> OffsetFile::finish(std::uint64_t size) {
    FILE_END_OF_FILE_INFO eof{};
    eof.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    if (SetFileInformationByHandle(handle_, FileEndOfFileInfo, &eof, sizeof eof) == 0) {
        return win_fail("ustalenie rozmiaru pliku");
    }
    CloseHandle(std::exchange(handle_, nullptr));
    return {};
}

#else
// Uchwyt = deskryptor + 1, żeby zero znaczyło „zamknięty”.
namespace {

int fd_of(void* handle) {
    return static_cast<int>(reinterpret_cast<std::intptr_t>(handle) - 1);  // NOLINT
}

void* handle_of(int fd) {
    return reinterpret_cast<void*>(std::intptr_t{fd} + 1);  // NOLINT
}

}  // namespace

std::optional<std::uint64_t> size_of(const std::filesystem::path& file) {
    struct stat st{};
    return ::stat(file.c_str(), &st) == 0 ? std::optional(static_cast<std::uint64_t>(st.st_size))
                                          : std::nullopt;
}

FileResult<OffsetFile> OffsetFile::create(const std::filesystem::path& file) {
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return win_fail("nie można utworzyć pliku " + common::utf8_of(file.filename()));
    }
    return OffsetFile(handle_of(fd));
}

FileResult<OffsetFile> OffsetFile::open_existing(const std::filesystem::path& file) {
    const int fd = ::open(file.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return win_fail("nie można otworzyć pliku " + common::utf8_of(file.filename()));
    }
    OffsetFile out(handle_of(fd));
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        return std::unexpected("plik " + common::utf8_of(file.filename()) + " nie jest zwykłym plikiem");
    }
    return out;
}

OffsetFile::OffsetFile(OffsetFile&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

OffsetFile& OffsetFile::operator=(OffsetFile&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            ::close(fd_of(handle_));
        }
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

OffsetFile::~OffsetFile() {
    if (handle_ != nullptr) {
        ::close(fd_of(handle_));
    }
}

FileResult<void> OffsetFile::write_at(std::uint64_t offset, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::pwrite(fd_of(handle_), bytes.data(), bytes.size(), static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return win_fail("zapis pliku");
        }
        offset += static_cast<std::uint64_t>(n);
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
    return {};
}

FileResult<void> OffsetFile::finish(std::uint64_t size) {
    if (::ftruncate(fd_of(handle_), static_cast<off_t>(size)) != 0) {
        return win_fail("ustalenie rozmiaru pliku");
    }
    if (::close(fd_of(std::exchange(handle_, nullptr))) != 0) {
        return win_fail("zapis pliku");
    }
    return {};
}
#endif

FileResult<crypto::Sha256Digest> sha256_file(const std::filesystem::path& file,
                                             const std::function<bool(std::uint64_t bytes)>& step) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("nie można otworzyć " + common::utf8_of(file.filename()));
    }
    crypto::Sha256 h;
    std::array<char, std::size_t{1} << 16U> buf{};
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        h.update(std::string_view(buf.data(), n));
        if (step && !step(n)) {
            return std::unexpected("przerwany odczyt " + common::utf8_of(file.filename()));
        }
    }
    if (in.bad()) {
        return std::unexpected("odczyt " + common::utf8_of(file.filename()));
    }
    return h.finalize();
}

FileResult<void> save_manifest(const std::filesystem::path& data_dir, std::string_view sha256_hex,
                               std::string_view canonical) {
    const auto dir = data_dir / "manifests";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return std::unexpected("katalog manifestów: " + es::common::error_text(ec));
    }
    const auto target = dir / (std::string(sha256_hex) + ".json");
#ifndef _WIN32
    if (size_of(target) == canonical.size()) {
        return {};
    }
    const std::span bytes(reinterpret_cast<const std::uint8_t*>(canonical.data()),
                          canonical.size());  // NOLINT
    if (storage::write_file_atomic(target, bytes) != storage::AtomicWrite::ok) {
        return std::unexpected("zapis manifestu");
    }
    return {};
#else
    // Własny plik tymczasowy na zapis: dwa zapisy tego samego manifestu (np. dwie kopie klienta) się nie
    // mieszają.
    static std::atomic<unsigned> counter{0};
    const auto tmp = dir / (std::string(sha256_hex) + "." + std::to_string(GetCurrentProcessId()) + "." +
                            std::to_string(++counter) + ".tmp");
    HANDLE h =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return win_fail("zapis manifestu");
    }
    bool ok = true;
    for (std::string_view rest = canonical; ok && !rest.empty();) {
        DWORD written = 0;
        const DWORD want =
            rest.size() > (DWORD{1} << 30U) ? (DWORD{1} << 30U) : static_cast<DWORD>(rest.size());
        ok = WriteFile(h, rest.data(), want, &written, nullptr) != 0 && written > 0;
        rest.remove_prefix(written);
    }
    ok = ok && FlushFileBuffers(h) != 0;  // treść na dysku przed podmianą nazwy (utrata zasilania)
    ok = CloseHandle(h) != 0 && ok;
    if (!ok) {
        auto err = win_fail("zapis manifestu");
        DeleteFileW(tmp.c_str());
        return err;
    }
    // Nazwa = SHA-256 treści: istniejący manifest tego rozmiaru to ten sam plik, nie podmieniamy go
    // (czytelnik dostałby chwilowy błąd); inny rozmiar = uszkodzony (np. po utracie zasilania), podmiana.
    if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) == 0) {
        if (size_of(target) == canonical.size()) {
            DeleteFileW(tmp.c_str());
            return {};
        }
        if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
            0) {
            auto err = win_fail("zapis manifestu");
            DeleteFileW(tmp.c_str());
            return err;
        }
    }
    return {};
#endif
}

FileResult<std::string> load_manifest(const std::filesystem::path& data_dir, std::string_view sha256_hex,
                                      std::uint64_t max_bytes) {
    const auto file = data_dir / "manifests" / (std::string(sha256_hex) + ".json");
    if (const auto size = size_of(file); size && *size > max_bytes) {
        return std::unexpected("manifest instalacji ponad limit rozmiaru");
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("brak manifestu instalacji");
    }
    return std::string(std::istreambuf_iterator<char>(in), {});
}

}  // namespace es::cli::infra
