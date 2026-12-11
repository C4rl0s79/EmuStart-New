#include "es/common/error_text.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <system_error>
#endif

namespace es::common {

std::string system_error_text(int code) {
    std::string out;
#ifdef _WIN32
    wchar_t buf[1024];  // NOLINT(*-avoid-c-arrays): bufor dla FormatMessageW
    const DWORD n =
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                       static_cast<DWORD>(code), 0, buf, static_cast<DWORD>(std::size(buf)), nullptr);
    if (n > 0) {
        const int len =
            WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
        if (len > 0) {
            out.resize(static_cast<std::size_t>(len));
            WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), out.data(), len, nullptr, nullptr);
        }
    }
    if (out.empty()) {
        out = "błąd systemu " + std::to_string(code);
    }
#else
    out = std::system_category().message(code);
#endif
    while (!out.empty() &&
           (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    return out;
}

}  // namespace es::common
