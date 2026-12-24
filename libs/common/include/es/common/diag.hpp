#pragma once

// Tryb diagnostyczny (7-18): pomiary klienta i serwera do śledzenia na żywo. Wyłączony, dopóki nie istnieje
// `Session`; wtedy `line` nic nie robi, a kosztowne składanie tekstu poprzedza `on()`.

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace es::common::diag {

using Sink = std::function<void(std::string_view)>;

// Plik z czasem przy każdej linii; po `max_bytes` poprzednia treść zostaje w `<plik>.1`.
[[nodiscard]] Sink file_sink(std::filesystem::path file, std::uint64_t max_bytes = std::uint64_t{20} << 20U);

// Włącza tryb na czas życia obiektu (jeden w programie) i co `pulse` zapisuje zużycie pamięci i procesora.
class Session {
public:
    explicit Session(Sink sink, std::chrono::milliseconds pulse = std::chrono::minutes(1));
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;
    ~Session();

private:
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::jthread pulse_;
};

[[nodiscard]] bool on() noexcept;
// Z dowolnego wątku; tekst przechodzi przez `redact`.
void line(std::string_view text);

using Clock = std::chrono::steady_clock;
[[nodiscard]] std::int64_t ms_since(Clock::time_point start);
// „3.2 MB w 410 ms (7.8 MB/s)”; prędkość dopiero od 0,1 MB.
[[nodiscard]] std::string amount(std::uint64_t bytes, std::int64_t ms);
// Adres bez części po `?` i bez segmentów `klucz=wartość` (podpisane adresy CDN).
[[nodiscard]] std::string address(std::string_view url);

}  // namespace es::common::diag
