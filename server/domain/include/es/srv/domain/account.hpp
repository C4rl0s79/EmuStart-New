#pragma once

// Szkielet encji kont i urządzeń serwera (es_srv_domain): czysta logika bez SQLite, sieci i UI. Encje
// odpowiadają tabelom `users`, `devices`, `enroll_pending` z docs/db/server-schema.md; odwzorowanie na DTO z
// es_api jest tu, żeby warstwy wyżej (http, app) nie powtarzały reguł. Reguły stanu (kto jest „aktywny”,
// kiedy zgłoszenie wygasło) żyją wyłącznie w tym pliku (ADR 0018: rola, stan konta i stan urządzenia są
// sprawdzane przy każdym żądaniu).

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace es::srv::domain {

using Id = std::int64_t;
using UnixMs = std::int64_t;

struct User {
    Id id = 0;
    std::string login;
    api::UserRole role = api::UserRole::user;
    std::optional<UnixMs> created_at;
    std::optional<UnixMs> disabled_at;

    [[nodiscard]] bool disabled() const noexcept { return disabled_at.has_value(); }
    [[nodiscard]] bool is_admin() const noexcept { return role == api::UserRole::admin && !disabled(); }

    friend bool operator==(const User&, const User&) = default;
};

struct DeviceRecord {
    Id id = 0;
    Id user_id = 0;
    std::string name;
    api::DeviceState state = api::DeviceState::pending;
    UnixMs created_at = 0;
    std::optional<UnixMs> last_seen;
    std::optional<UnixMs> revoked_at;

    friend bool operator==(const DeviceRecord&, const DeviceRecord&) = default;
};

// Zgłoszenie rejestracji (`enroll_pending`). Stan wynika z kolumn, nie jest przechowywany.
struct EnrollPending {
    Id id = 0;
    Id user_id = 0;
    std::string device_name;
    UnixMs created_at = 0;
    UnixMs expires_at = 0;
    std::optional<UnixMs> decided_at;
    std::optional<bool> allowed;  // `allowed` z tabeli: 1 = zatwierdzone, 0 = odrzucone

    friend bool operator==(const EnrollPending&, const EnrollPending&) = default;
};

// pending / approved / denied / expired w chwili `now` (zgłoszenie wygasa po 10 min, ale nie po decyzji).
[[nodiscard]] api::EnrollState enroll_state(const EnrollPending& request, UnixMs now) noexcept;

// Zgłoszenie można rozstrzygnąć tylko raz i tylko przed wygaśnięciem (decyzja po fakcie → 409 conflict).
[[nodiscard]] bool can_decide(const EnrollPending& request, UnixMs now) noexcept;

// Urządzenie może dostać token dostępu: urządzenie aktywne, konto nie wyłączone (jedna odpowiedź 401 w
// pozostałych przypadkach, openapi `/auth/token`).
[[nodiscard]] bool can_issue_access_token(const DeviceRecord& device, const User& owner) noexcept;

// Operacje admina z klienta (`/devices/pending*`): rola admin, konto aktywne.
[[nodiscard]] bool can_manage_enrollments(const User& user) noexcept;

// Odwzorowanie na DTO. `current_device_id` oznacza urządzenie bieżącego żądania (`Device.current`).
[[nodiscard]] api::UserSelf to_dto(const User& user);
[[nodiscard]] api::Device to_dto(const DeviceRecord& device, Id current_device_id);
[[nodiscard]] api::EnrollRequestInfo to_dto(const EnrollPending& request, const User& owner, UnixMs now);

}  // namespace es::srv::domain
