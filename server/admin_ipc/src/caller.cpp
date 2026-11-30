#include "es/srv/admin_ipc/caller.hpp"

#include <algorithm>
#include <string_view>

namespace es::srv::admin_ipc {

namespace {

// SID w postaci tekstowej z wyłącznie dozwolonymi znakami (chroni SDDL przed wstrzyknięciem z konfiguracji).
bool plain_sid(const std::string& sid) {
    return sid.starts_with("S-1-") && sid.size() <= 184 &&
           std::ranges::all_of(sid, [](char c) { return (c >= '0' && c <= '9') || c == '-' || c == 'S'; });
}

}  // namespace

const char* to_string(CallerReject r) noexcept {
    switch (r) {
        case CallerReject::no_identity:
            return "no_identity";
        case CallerReject::foreign_sid:
            return "foreign_sid";
        case CallerReject::not_console_session:
            return "not_console_session";
    }
    return "unknown";
}

std::optional<CallerReject> check_caller(const std::optional<CallerInfo>& caller,
                                         const CallerPolicy& policy) {
    if (!caller || caller->sid.empty() || policy.server_sid.empty()) {
        return CallerReject::no_identity;
    }
    const bool allowed_sid = caller->sid == policy.server_sid ||
                             std::ranges::find(policy.extra_sids, caller->sid) != policy.extra_sids.end();
    if (!allowed_sid) {
        return CallerReject::foreign_sid;
    }
    if (policy.console_session == kNoConsoleSession || caller->session != policy.console_session) {
        return CallerReject::not_console_session;
    }
    return std::nullopt;
}

std::string pipe_sddl(const std::string& server_sid, const std::vector<std::string>& extra_sids) {
    // D:P = chroniona DACL; GA = GENERIC_ALL; SY = SYSTEM.
    std::string sddl = "D:P";
    const auto ace = [&](const std::string& sid) { sddl += "(A;;GA;;;" + sid + ")"; };
    constexpr std::string_view kSystem = "S-1-5-18";  // zawsze jako „SY” na końcu
    if (plain_sid(server_sid) && server_sid != kSystem) {
        ace(server_sid);
    }
    for (const std::string& sid : extra_sids) {
        if (plain_sid(sid) && sid != server_sid && sid != kSystem) {
            ace(sid);
        }
    }
    sddl += "(A;;GA;;;SY)";
    return sddl;
}

}  // namespace es::srv::admin_ipc
