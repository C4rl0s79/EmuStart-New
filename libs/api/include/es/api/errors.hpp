#pragma once

#include "es/api/enums.hpp"

#include <cstdint>
#include <string_view>

namespace es::api {

inline constexpr int kApiVersion = 1;
inline constexpr std::string_view kApiPrefix = "/api/v1";

// Jedna tablica `ErrorCode` -> status HTTP, wspólna dla serwera i klienta (docs/spec/enums.md, C-3).
[[nodiscard]] int http_status(ErrorCode code) noexcept;

// Kody zamknięcia WebSocket (docs/spec/enums.md, "Stałe liczbowe"; docs/api/events.md).
namespace ws_close {
inline constexpr std::uint16_t normal = 1000;
inline constexpr std::uint16_t going_away = 1001;
inline constexpr std::uint16_t protocol_error = 1002;
inline constexpr std::uint16_t unsupported_data = 1003;
inline constexpr std::uint16_t policy_violation = 1008;
inline constexpr std::uint16_t message_too_big = 1009;
inline constexpr std::uint16_t internal_error = 1011;
inline constexpr std::uint16_t try_again_later = 1013;
inline constexpr std::uint16_t auth_timeout = 4000;
inline constexpr std::uint16_t unauthorized = 4001;
inline constexpr std::uint16_t device_revoked = 4004;
inline constexpr std::uint16_t heartbeat_timeout = 4008;
inline constexpr std::uint16_t slow_consumer = 4009;
}  // namespace ws_close

}  // namespace es::api
