#pragma once

// Czynności konta `admin` dostępne z klienta: poprawianie dopasowania opisu (8-70) i
// zatwierdzanie urządzeń (ARCHITECTURE §6.8 pkt 3): lista zgłoszeń i decyzja, tylko
// ze strefy prywatnej. Konto bez roli `admin` albo strefa publiczna → 403, wtedy `list` zwraca nullopt (UI
// nie pyta dalej).

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

class DeviceApprovals {
public:
    explicit DeviceApprovals(Session& session) noexcept : session_(&session) {}

    [[nodiscard]] ClientResult<std::optional<std::vector<api::EnrollRequestInfo>>> list();
    [[nodiscard]] ClientResult<void> decide(std::int64_t request_id, bool allow);

    // Opisy: 404 = gra spoza ROM-ów serwera.
    [[nodiscard]] ClientResult<api::DescriptionCandidates> find_description(const std::string& game,
                                                                            const std::string& query);
    [[nodiscard]] ClientResult<void> set_description(const std::string& game,
                                                     const api::DescriptionMatch& match);
    // Miejsce wydania gry (8-75); obowiązuje u wszystkich graczy.
    [[nodiscard]] ClientResult<void> set_release(const std::string& game, const api::ReleaseFix& fix);

private:
    Session* session_;
};

}  // namespace es::cli::app
