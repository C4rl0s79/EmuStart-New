#include "es/common/file_ops.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cwctype>
#endif

namespace es::common {

#ifdef _WIN32

namespace {

std::uint64_t join(DWORD high, DWORD low) {
    return (std::uint64_t{high} << 32U) | low;
}

}  // namespace

std::optional<bool> link_state(const std::filesystem::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a == INVALID_FILE_ATTRIBUTES ? std::nullopt
                                        : std::optional((a & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
}

std::optional<FileStamp> file_stamp(const std::filesystem::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) == 0) {
        return std::nullopt;
    }
    return FileStamp{join(a.nFileSizeHigh, a.nFileSizeLow),
                     join(a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime),
                     (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0};
}

bool set_file_ticks(const std::filesystem::path& file, std::uint64_t ticks) {
    const FILETIME t{static_cast<DWORD>(ticks & 0xFFFFFFFFU), static_cast<DWORD>(ticks >> 32U)};
    HANDLE h = CreateFileW(file.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return false;
    }
    const bool ok = SetFileTime(h, nullptr, nullptr, &t) != 0;
    CloseHandle(h);
    return ok;
}

std::error_code move_durable(const std::filesystem::path& from, const std::filesystem::path& to, bool copy) {
    const DWORD flags =
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH | (copy ? MOVEFILE_COPY_ALLOWED : 0U);
    return MoveFileExW(from.c_str(), to.c_str(), flags) != 0
               ? std::error_code()
               : std::error_code(static_cast<int>(GetLastError()), std::system_category());
}

std::wstring lower_case(std::wstring text) {
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

#else

namespace {

constexpr std::uint64_t kTicksPerSecond = 10'000'000;

std::error_code sync_path(const std::filesystem::path& path, int flags) {
    const int fd = ::open(path.c_str(), flags | O_CLOEXEC);
    if (fd < 0) {
        return {errno, std::system_category()};
    }
    const int e = ::fsync(fd) == 0 ? 0 : errno;
    ::close(fd);
    return {e, std::system_category()};
}

}  // namespace

std::optional<bool> link_state(const std::filesystem::path& path) {
    struct stat st{};
    return ::lstat(path.c_str(), &st) == 0 ? std::optional(S_ISLNK(st.st_mode)) : std::nullopt;
}

std::optional<FileStamp> file_stamp(const std::filesystem::path& file) {
    struct stat st{};
    if (::stat(file.c_str(), &st) != 0) {
        return std::nullopt;
    }
    const std::int64_t ticks = st.st_mtim.tv_sec * static_cast<std::int64_t>(kTicksPerSecond) +
                               st.st_mtim.tv_nsec / 100 + kTicksTo1970;
    return FileStamp{static_cast<std::uint64_t>(st.st_size), static_cast<std::uint64_t>(ticks),
                     S_ISDIR(st.st_mode)};
}

bool set_file_ticks(const std::filesystem::path& file, std::uint64_t ticks) {
    const std::uint64_t unix_ticks = ticks - static_cast<std::uint64_t>(kTicksTo1970);
    timespec now{};
    now.tv_nsec = UTIME_OMIT;
    timespec changed{};
    changed.tv_sec = static_cast<time_t>(unix_ticks / kTicksPerSecond);
    changed.tv_nsec = static_cast<long>(unix_ticks % kTicksPerSecond * 100);
    const std::array<timespec, 2> times{now, changed};
    return ::utimensat(AT_FDCWD, file.c_str(), times.data(), 0) == 0;
}

std::error_code move_durable(const std::filesystem::path& from, const std::filesystem::path& to, bool copy) {
    if (::rename(from.c_str(), to.c_str()) != 0) {
        std::error_code ec(errno, std::system_category());
        if (!copy || ec != std::errc::cross_device_link) {
            return ec;
        }
        // Między pamięciami: pełna kopia pod nazwą tymczasową, dopiero potem docelowa nazwa.
        std::filesystem::path part = to;
        part += ".es-move";
        std::filesystem::copy_file(from, part, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            ec = sync_path(part, O_WRONLY);
        }
        if (!ec && ::rename(part.c_str(), to.c_str()) != 0) {
            ec = {errno, std::system_category()};
        }
        std::error_code ignored;
        if (ec) {
            std::filesystem::remove(part, ignored);
            return ec;
        }
        std::filesystem::remove(from, ec);
        if (ec) {
            return ec;
        }
    }
    (void)sync_path(to.parent_path(), O_RDONLY | O_DIRECTORY);  // nowa nazwa na nośniku
    return {};
}

std::wstring lower_case(std::wstring text) {
    std::ranges::transform(text, text.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
    });
    return text;
}

#endif

}  // namespace es::common
