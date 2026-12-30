#include "es/common/diag.hpp"

#include "es/common/redact.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Po windows.h:
#include <psapi.h>
#endif

namespace es::common::diag {

namespace {

std::atomic<bool> g_on{false};

struct Shared {
    std::mutex mutex;
    Sink sink;
};

Shared& shared() {
    static Shared s;
    return s;
}

std::string number(double v) {
    std::array<char, 32> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%.1f", v);
    return {buf.data(), static_cast<std::size_t>(n > 0 ? n : 0)};
}

std::string now_text() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) {
        return "?";
    }
#else
    if (localtime_r(&t, &tm) == nullptr) {
        return "?";
    }
#endif
    std::array<char, 32> buf{};
    const std::size_t n = std::strftime(buf.data(), buf.size(), "%Y-%m-%d %H:%M:%S", &tm);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::string out(buf.data(), n);
    const std::string frac = std::to_string(ms);
    return out + '.' + std::string(3 - frac.size(), '0') + frac;
}

#ifdef _WIN32
std::uint64_t ticks(const FILETIME& t) {
    return (std::uint64_t{t.dwHighDateTime} << 32U) | t.dwLowDateTime;
}
#endif

// Procesor w procentach jednego rdzenia od poprzedniego pomiaru.
class Usage {
public:
    std::string text() {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX mem{};
        mem.cb = sizeof mem;
        MEMORYSTATUSEX all{};
        all.dwLength = sizeof all;
        FILETIME created{};
        FILETIME ended{};
        FILETIME kernel{};
        FILETIME user{};
        HANDLE self = GetCurrentProcess();
        if (K32GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),  // NOLINT
                                    sizeof mem) == 0 ||
            GlobalMemoryStatusEx(&all) == 0 || GetProcessTimes(self, &created, &ended, &kernel, &user) == 0) {
            return "zużycie: brak danych";
        }
        const std::uint64_t cpu = ticks(kernel) + ticks(user);
        const auto at = Clock::now();
        const double seconds = std::chrono::duration<double>(at - at_).count();
        const double percent = seconds > 0 ? static_cast<double>(cpu - cpu_) / 1e5 / seconds : 0;
        cpu_ = cpu;
        at_ = at;
        return "zużycie: pamięć " + std::to_string(mem.PrivateUsage >> 20U) + " MB, procesor " +
               number(percent) + "% rdzenia, wolne w systemie " + std::to_string(all.ullAvailPhys >> 20U) +
               " MB";
#else
        return "zużycie: brak danych";
#endif
    }

#ifdef _WIN32
private:
    std::uint64_t cpu_ = 0;
    Clock::time_point at_ = Clock::now();
#endif
};

}  // namespace

Sink file_sink(std::filesystem::path file, std::uint64_t max_bytes) {
    struct State {
        std::filesystem::path file;
        std::uint64_t max;
        std::uint64_t size = 0;
        std::ofstream out;
        void open(std::ios::openmode mode = std::ios::app) {
            std::error_code ec;
            std::filesystem::create_directories(file.parent_path(), ec);
            out.open(file, std::ios::binary | mode);
            out.seekp(0, std::ios::end);  // bez `file_size`: fałszywy alarm clang-tidy w MSVC
            const std::streamoff at = out.tellp();
            size = at > 0 ? static_cast<std::uint64_t>(at) : 0;
        }
    };
    auto s = std::make_shared<State>(State{std::move(file), max_bytes, 0, {}});
    s->open();
    return [s](std::string_view text) {
        const std::string full = now_text() + ' ' + std::string(text) + '\n';
        if (s->size > 0 && s->size + full.size() > s->max) {
            s->out.close();
            auto old = s->file;
            old += ".1";
            std::error_code ec;
            std::filesystem::rename(s->file, old, ec);
            if (ec) {
                s->open(std::ios::trunc);  // ktoś trzyma plik: ważniejszy limit niż historia
            } else {
                s->open();
            }
        }
        s->out.write(full.data(), static_cast<std::streamsize>(full.size()));
        s->out.flush();
        s->size += full.size();
    };
}

Session::Session(Sink sink, std::chrono::milliseconds pulse) {
    {
        const std::scoped_lock lock(shared().mutex);
        shared().sink = std::move(sink);
    }
    g_on = true;
    pulse_ = std::jthread([this, pulse](const std::stop_token& stop) {
        Usage usage;
        std::unique_lock lock(mutex_);
        while (!wake_.wait_for(lock, stop, pulse, [&] { return stop.stop_requested(); })) {
            line(usage.text());
        }
    });
}

Session::~Session() {
    pulse_.request_stop();
    if (pulse_.joinable()) {
        pulse_.join();
    }
    g_on = false;
    const std::scoped_lock lock(shared().mutex);
    shared().sink = nullptr;
}

bool on() noexcept {
    return g_on.load(std::memory_order_relaxed);
}

void line(std::string_view text) {
    if (!on()) {
        return;
    }
    // Adresy przychodzą też od niezalogowanych: krótka linia ogranicza pracę `redact` i przyrost pliku.
    constexpr std::size_t kMaxLine = 1000;
    std::string safe = redact(text.substr(0, kMaxLine));
    std::ranges::replace_if(
        safe, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');  // jeden wpis = jedna linia
    const std::scoped_lock lock(shared().mutex);
    if (shared().sink) {
        shared().sink(safe);
    }
}

std::int64_t ms_since(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

std::string amount(std::uint64_t bytes, std::int64_t ms) {
    const double mb = static_cast<double>(bytes) / 1e6;
    if (mb < 0.1) {
        return std::to_string(bytes) + " B w " + std::to_string(ms) + " ms";
    }
    std::string out = number(mb) + " MB w " + std::to_string(ms) + " ms";
    return ms > 0 ? out + " (" + number(mb * 1000 / static_cast<double>(ms)) + " MB/s)" : out;
}

std::string address(std::string_view url) {
    url = url.substr(0, url.find_first_of("?#"));
    std::string out;
    while (!url.empty()) {
        const std::size_t end = url.find('/');
        const std::string_view part = url.substr(0, end);
        out += part.find_first_of("=@") == std::string_view::npos ? part : std::string_view("…");
        if (end == std::string_view::npos) {
            break;
        }
        out += '/';
        url.remove_prefix(end + 1);
    }
    return out;
}

}  // namespace es::common::diag
