#pragma once

// Konta połączone z Google i zaproszenia (6b-16, EmustartNXT `invites.py`, `accounts.py`). Token zaproszenia
// przychodzi tu wyłącznie jako skrót SHA-256.

#include "es/crypto/hash.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::infra {

struct GoogleLink {
    domain::Id user_id = 0;
    std::string sub;  // stały identyfikator Google; e-mail służy tylko do wyświetlenia
    std::string email;
};

struct WebInvite {
    domain::Id id = 0;
    std::string email;
    std::optional<domain::Id> user_id;  // brak = gość sam zakłada konto
    crypto::Sha256Digest token_hash{};
    domain::UnixMs created_at = 0;
    domain::UnixMs expires_at = 0;
};

class WebStore {
public:
    explicit WebStore(Database& db) noexcept : db_(&db) {}

    [[nodiscard]] DbResult<std::optional<GoogleLink>> find_link(std::string_view sub);
    [[nodiscard]] DbResult<std::vector<GoogleLink>> links();
    // Konto ma jedno konto Google i odwrotnie: poprzednie połączenia obu stron znikają.
    [[nodiscard]] DbResult<void> link(domain::Id user_id, std::string_view sub, std::string_view email,
                                      domain::UnixMs now);
    [[nodiscard]] DbResult<bool> unlink(domain::Id user_id);

    // Nowe zaproszenie zastępuje poprzednie na ten sam adres.
    [[nodiscard]] DbResult<domain::Id> put_invite(const WebInvite& invite);
    [[nodiscard]] DbResult<std::vector<WebInvite>> invites();  // także wygasłe, do sprzątnięcia w panelu
    [[nodiscard]] DbResult<std::optional<WebInvite>> find_invite(std::string_view email, domain::UnixMs now);
    [[nodiscard]] DbResult<std::optional<WebInvite>> find_invite(const crypto::Sha256Digest& token_hash,
                                                                 domain::UnixMs now);
    // Zużycie albo usunięcie; false = już go nie ma.
    [[nodiscard]] DbResult<bool> delete_invite(domain::Id id);

private:
    Database* db_;
};

}  // namespace es::srv::infra
