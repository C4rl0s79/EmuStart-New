#pragma once

// Kontrola wywołującego panel lokalny (ADR 0019). Czysta logika bez wywołań systemowych: dane o kliencie
// zbiera pipe.cpp, decyzję podejmuje `check_caller`, więc reguły da się przetestować bez drugiego
// konta Windows i bez drugiej sesji.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace es::srv::admin_ipc {

// Brak sesji konsoli (WTSGetActiveConsoleSessionId bez zalogowanego użytkownika).
inline constexpr std::uint32_t kNoConsoleSession = 0xFFFFFFFFU;

struct CallerInfo {
    std::string sid;            // SID użytkownika tokenu klienta po ImpersonateNamedPipeClient ("S-1-5-...")
    std::uint32_t session = 0;  // GetNamedPipeClientSessionId
};

struct CallerPolicy {
    std::string server_sid;               // SID konta, na którym działa serwer
    std::vector<std::string> extra_sids;  // jawnie dopuszczone w konfiguracji (domyślnie brak)
    std::uint32_t console_session = kNoConsoleSession;
};

enum class CallerReject {
    no_identity,         // nie udało się ustalić SID albo sesji klienta
    foreign_sid,         // inny użytkownik niż konto serwera (i spoza listy dodatkowej)
    not_console_session  // np. sesja RDP; narzędzia zdalnego dostępu do sesji konsoli działają w sesji konsoli
};

[[nodiscard]] const char* to_string(CallerReject r) noexcept;

// nullopt = wywołujący dopuszczony.
[[nodiscard]] std::optional<CallerReject> check_caller(const std::optional<CallerInfo>& caller,
                                                       const CallerPolicy& policy);

// DACL pipe w SDDL: chroniona (bez dziedziczenia), pełny dostęp tylko dla SID serwera, SID-ów dodatkowych
// i SYSTEM. Administrators i inni użytkownicy nie mają wpisu.
[[nodiscard]] std::string pipe_sddl(const std::string& server_sid,
                                    const std::vector<std::string>& extra_sids);

}  // namespace es::srv::admin_ipc
