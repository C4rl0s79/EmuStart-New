#include "es/storage/atomic_file.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <random>
#include <string>

namespace es::storage {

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

}  // namespace es::storage
