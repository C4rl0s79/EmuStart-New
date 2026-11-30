#include "es/srv/domain/account.hpp"

namespace es::srv::domain {

api::EnrollState enroll_state(const EnrollPending& request, UnixMs now) noexcept {
    if (request.decided_at.has_value()) {
        // Rozstrzygnięte zgłoszenie zachowuje decyzję (brak `allowed` przy `decided_at` traktujemy jak
        // odmowę).
        return request.allowed.value_or(false) ? api::EnrollState::approved : api::EnrollState::denied;
    }
    return now >= request.expires_at ? api::EnrollState::expired : api::EnrollState::pending;
}

bool can_decide(const EnrollPending& request, UnixMs now) noexcept {
    return enroll_state(request, now) == api::EnrollState::pending;
}

bool can_issue_access_token(const DeviceRecord& device, const User& owner) noexcept {
    // Ta sama reguła co trigger `devices_revoke_tokens`: unieważnione = `revoked_at` ustawione albo stan !=
    // active.
    return device.state == api::DeviceState::active && !device.revoked_at.has_value() && !owner.disabled() &&
           device.user_id == owner.id;
}

bool can_manage_enrollments(const User& user) noexcept {
    return user.is_admin();
}

api::UserSelf to_dto(const User& user) {
    return api::UserSelf{user.id, user.login, user.role};
}

api::Device to_dto(const DeviceRecord& device, Id current_device_id) {
    api::Device out;
    out.id = device.id;
    out.name = device.name;
    out.state = device.state;
    out.created_at = device.created_at;
    out.last_seen = device.last_seen;
    out.revoked_at = device.revoked_at;
    out.current = device.id == current_device_id;
    return out;
}

api::EnrollRequestInfo to_dto(const EnrollPending& request, const User& owner, UnixMs now) {
    api::EnrollRequestInfo out;
    out.id = request.id;
    out.user_id = request.user_id;
    out.login = owner.login;
    out.device_name = request.device_name;
    out.created_at = request.created_at;
    out.expires_at = request.expires_at;
    out.state = enroll_state(request, now);
    return out;
}

}  // namespace es::srv::domain
