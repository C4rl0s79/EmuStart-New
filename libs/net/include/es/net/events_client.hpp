#pragma once

// Kanał zdarzeń klienta (`GET /api/v1/events`, docs/api/events.md) przez WebSocket z tym samym pinem SPKI co
// HTTPS (ADR 0006): `Authorization` w żądaniu upgrade, nigdy w URL. Odczyt ramek z limitem czasu i rozmiaru.

#include "es/net/https_client.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace es::net {

struct EventsOptions {
    std::chrono::milliseconds connect_timeout{10'000};
    std::size_t max_frame_bytes = std::size_t{1} << 20U;
};

class EventsClient {
public:
    EventsClient(std::vector<Endpoint> endpoints, std::string spki_sha256, std::string host_header,
                 EventsOptions options = {});
    EventsClient(const EventsClient&) = delete;
    EventsClient& operator=(const EventsClient&) = delete;
    EventsClient(EventsClient&&) noexcept;
    EventsClient& operator=(EventsClient&&) noexcept;
    ~EventsClient();

    // Połączenie z pierwszym działającym adresem; `pin_mismatch` wygrywa z innymi błędami, gdy żaden nie
    // działa.
    [[nodiscard]] NetResult<void> connect(const std::string& access_token);
    // Następna ramka tekstowa; nullopt = brak ramki w `timeout`. Zamknięcie przez serwer → błąd `protocol`
    // z kodem zamknięcia w `close_code()`.
    [[nodiscard]] NetResult<std::optional<std::string>> read(std::chrono::milliseconds timeout);
    [[nodiscard]] NetResult<void> send(const std::string& text);
    [[nodiscard]] std::optional<std::uint16_t> close_code() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace es::net
