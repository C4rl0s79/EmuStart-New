#pragma once

// Ramki WebSocket `GET /api/v1/events` (docs/api/events.md §3–4). Ramka to `{type, seq, data}`; `seq` liczy
// nadawca w obrębie połączenia. Hub serializuje `data` zdarzenia raz (`event_data`), a każde połączenie
// składa kopertę z własnym `seq` (`wrap_event`), bez ponownej serializacji.
//
// Parsowanie jest ścisłe jak dla DTO (dto.hpp): zły JSON → `bad_request`; nieznane pole, zły typ, wartość
// spoza zakresu → `validation_failed`; nieznany `type` → `validation_failed` ze wskaźnikiem `/type`.

#include "es/api/dto.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace es::api {

inline constexpr int kHeartbeatS = 30;
inline constexpr std::size_t kMaxClientFrame = 4096;                    // ramka od klienta
inline constexpr std::size_t kMaxServerFrame = std::size_t{80} << 10U;  // ramka od serwera
inline constexpr std::size_t kMaxDeltaData = std::size_t{64} << 10U;    // `library.delta` w `data`
inline constexpr std::size_t kMaxDeltaUpserts = 500;
inline constexpr std::size_t kMaxDeltaDeletes = 2000;

struct HelloEvent {
    std::string server_id;
    std::int64_t server_rev = 0;
    std::int64_t device_id = 0;
    std::int64_t user_id = 0;
    UserRole role = UserRole::user;
    NetworkZone zone = NetworkZone::private_;
    std::int64_t token_expires_at = 0;

    friend bool operator==(const HelloEvent&, const HelloEvent&) = default;
};

struct AuthEvent {
    std::string access_token;

    friend bool operator==(const AuthEvent&, const AuthEvent&) = default;
};

struct PingEvent {
    std::int64_t t = 0;
    friend bool operator==(const PingEvent&, const PingEvent&) = default;
};

struct PongEvent {
    std::int64_t t = 0;
    friend bool operator==(const PongEvent&, const PongEvent&) = default;
};

struct LibraryDeltaEvent {
    std::int64_t from_rev = 0;
    std::int64_t rev = 0;
    std::vector<LibraryItem> upserts;  // ≤ kMaxDeltaUpserts
    std::vector<std::string> deletes;  // ≤ kMaxDeltaDeletes

    friend bool operator==(const LibraryDeltaEvent&, const LibraryDeltaEvent&) = default;
};

struct ResyncHintEvent {
    std::int64_t rev = 0;
    ResyncReason reason = ResyncReason::delta_too_large;

    friend bool operator==(const ResyncHintEvent&, const ResyncHintEvent&) = default;
};

struct DeviceRevokedEvent {
    std::int64_t device_id = 0;
    friend bool operator==(const DeviceRevokedEvent&, const DeviceRevokedEvent&) = default;
};

// Postęp zadania serwera (events.md §4.7, tylko kanał panelu): jednostka `done`/`total` zależy od `kind`.
struct JobProgressEvent {
    std::int64_t job_id = 0;
    ServerJobKind kind = ServerJobKind::gc;
    ServerJobState state = ServerJobState::queued;
    std::int64_t done = 0;
    std::int64_t total = 0;
    std::optional<std::string> phase;   // faza zadania wieloetapowego, ≤ 32 znaki `[a-z_]`
    std::optional<std::string> target;  // ≤ 128
    std::int64_t next_run_at = 0;       // ms UTC; ma sens w stanach `queued` i `retry_wait`
    friend bool operator==(const JobProgressEvent&, const JobProgressEvent&) = default;
};
// Nowe zgłoszenie urządzenia (events.md §4.10): konta `admin` w strefie prywatnej i panel.
struct EnrollRequestedEvent {
    std::int64_t request_id = 0;
    std::string login;
    std::string device_name;
    std::int64_t expires_at = 0;
    friend bool operator==(const EnrollRequestedEvent&, const EnrollRequestedEvent&) = default;
};
// Panel lokalny: konto GOG wymaga ponownego logowania (events.md §4.8). `detail` bez tokenów i surowych
// odpowiedzi GOG.
struct GogAuthRequiredEvent {
    std::int64_t since = 0;
    std::optional<std::string> detail;
    friend bool operator==(const GogAuthRequiredEvent&, const GogAuthRequiredEvent&) = default;
};
// Nowe typy tylko na końcu: `type_of` korzysta z indeksów wariantu.
using EventData =
    std::variant<HelloEvent, AuthEvent, PingEvent, PongEvent, LibraryDeltaEvent, ResyncHintEvent,
                 DeviceRevokedEvent, JobProgressEvent, EnrollRequestedEvent, GogAuthRequiredEvent>;

struct EventFrame {
    std::int64_t seq = 1;
    EventData data;

    friend bool operator==(const EventFrame&, const EventFrame&) = default;
};

[[nodiscard]] EventType type_of(const EventData& data) noexcept;
// `data` zdarzenia jako zwarty JSON.
[[nodiscard]] std::string event_data(const EventData& data);
// `{"type":…,"seq":…,"data":<data_json>}`; `data_json` musi być wynikiem `event_data`.
[[nodiscard]] std::string wrap_event(EventType type, std::int64_t seq, std::string_view data_json);
[[nodiscard]] std::string to_json(const EventFrame& frame);

[[nodiscard]] ParseResult<EventFrame> parse_event_frame(std::string_view text,
                                                        std::size_t max_bytes) noexcept;

}  // namespace es::api
