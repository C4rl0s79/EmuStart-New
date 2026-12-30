#include "es/storage/atomic_file.hpp"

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
#include <unistd.h>

#include <cerrno>
#endif

#include <random>
#include <string>

namespace es::storage {

#ifdef _WIN32

AtomicWrite write_file_atomic(const std::filesystem::path& file, std::span<const std::uint8_t> bytes,
                              const std::function<void()>& before_replace, Durability durability) {
    const bool flush = durability == Durability::flushed;
    std::random_device rd;
    const std::filesystem::path tmp = file.parent_path() / (file.filename().wstring() + L".tmp-" +
                                                            std::to_wstring(rd()) + std::to_wstring(rd()));
    HANDLE h =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return AtomicWrite::create_failed;
    }
    DWORD written = 0;
    const BOOL wrote =
        bytes.size() <= MAXDWORD &&
        WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != FALSE;
    const BOOL flushed = !wrote ? FALSE : flush ? FlushFileBuffers(h) : TRUE;
    CloseHandle(h);
    const auto cleanup = [&] {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
    };
    if (wrote == FALSE || written != bytes.size() || flushed == FALSE) {
        cleanup();
        return AtomicWrite::write_failed;
    }
    try {
        if (before_replace) {
            before_replace();
        }
    } catch (...) {
        cleanup();
        return AtomicWrite::interrupted;
    }
    if (MoveFileExW(tmp.c_str(), file.c_str(),
                    MOVEFILE_REPLACE_EXISTING | (flush ? MOVEFILE_WRITE_THROUGH : 0U)) == FALSE) {
        cleanup();
        return AtomicWrite::replace_failed;
    }
    return AtomicWrite::ok;
}

bool flush_file(const std::filesystem::path& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
}

#else

namespace {

bool sync_path(const std::filesystem::path& path, int flags) {
    const int fd = ::open(path.c_str(), flags | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
}

bool write_all(int fd, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
    return true;
}

}  // namespace

AtomicWrite write_file_atomic(const std::filesystem::path& file, std::span<const std::uint8_t> bytes,
                              const std::function<void()>& before_replace, Durability durability) {
    const bool flush = durability == Durability::flushed;
    std::random_device rd;
    std::filesystem::path tmp = file;
    tmp += ".tmp-" + std::to_string(rd()) + std::to_string(rd());
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return AtomicWrite::create_failed;
    }
    bool ok = write_all(fd, bytes) && (!flush || ::fsync(fd) == 0);
    ok = ::close(fd) == 0 && ok;
    if (!ok) {
        ::unlink(tmp.c_str());
        return AtomicWrite::write_failed;
    }
    try {
        if (before_replace) {
            before_replace();
        }
    } catch (...) {
        ::unlink(tmp.c_str());
        return AtomicWrite::interrupted;
    }
    if (::rename(tmp.c_str(), file.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return AtomicWrite::replace_failed;
    }
    if (flush) {
        (void)sync_path(file.parent_path(), O_RDONLY | O_DIRECTORY);  // nowa nazwa na nośniku
    }
    return AtomicWrite::ok;
}

bool flush_file(const std::filesystem::path& file) {
    return sync_path(file, O_WRONLY) || errno == EACCES;
}

#endif

}  // namespace es::storage
