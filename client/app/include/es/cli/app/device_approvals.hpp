#pragma once

// Zatwierdzanie urządzeń z klienta konta `admin` (ARCHITECTURE §6.8 pkt 3): lista zgłoszeń i decyzja, tylko
// ze strefy prywatnej. Konto bez roli `admin` albo strefa publiczna → 403, wtedy `list` zwraca nullopt (UI
// nie pyta dalej).

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace es::cli::app {

class DeviceApprovals {
public:
    explicit DeviceApprovals(Session& session) noexcept : session_(&session) {}

    [[nodiscard]] ClientResult<std::optional<std::vector<api::EnrollRequestInfo>>> list();
    [[nodiscard]] ClientResult<void> decide(std::int64_t request_id, bool allow);

private:
    Session* session_;
};

}  // namespace es::cli::app
