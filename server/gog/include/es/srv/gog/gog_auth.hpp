#pragma once

// Logowanie serwera do GOG (ADR 0001 „Konto i tokeny”, admin-local.yaml `/admin/gog/*`, T-46, R5-01).
// - `client_id` i `client_secret` aplikacji GOG Galaxy wpisuje administrator (`SecretName` gog_client_id,
//   gog_client_secret); nie ma ich w repozytorium.
// - `login_id` zastępuje `state` OAuth (GOG nie oddaje `state` w adresie końcowym): jeden naraz, w pamięci,
//   ważny 10 min, jednorazowy.
// - Kod i tokeny idą wyłącznie w treści POST (formularz), nigdy w adresie; tokeny w `SecretStore` (wpis
//   `gog.tokens`), nie w bazie, odpowiedziach API, `audit_log` ani logu.
// Wątki: wywołujący trzyma `db_mutex` (`DbLock`), jak cały panel; żądania do GOG idą z blokadą zwolnioną
// (`DbLock::unlocked`). Odświeżenie tokenu: jedno naraz.

#include "es/api/dto.hpp"
#include "es/api/events.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/secret_store.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::gog {

template <class T>
using GogResult = std::expected<T, api::ErrorCode>;

// Wysyłka żądania do GOG; w serwerze `PublicHttpsClient::send` z allowlistą `auth.gog.com`.
using GogTransport = std::function<net::NetResult<net::Response>(const net::PublicRequest&)>;

class GogAuth {
public:
    static constexpr std::string_view kTokensSecret = "gog.tokens";
    static constexpr std::int64_t kLoginTtlMs = 10LL * 60 * 1000;
    static constexpr std::int64_t kRefreshMarginMs = 5LL * 60 * 1000;

    GogAuth(infra::Database& db, infra::SecretStore& secrets, GogTransport transport,
            std::function<std::int64_t()> now);

    // Brak `gog_client_id` / `gog_client_secret` → conflict.
    [[nodiscard]] GogResult<api::GogLoginStart> start();
    // Zły, wygasły albo zastąpiony `login_id` → not_found; GOG odrzucił kod → validation_failed (422);
    // GOG niedostępny albo odpowiedź niezrozumiała → upstream_unavailable (502).
    [[nodiscard]] GogResult<void> finish(const api::GogLoginFinish& req, std::string_view actor);
    [[nodiscard]] GogResult<api::GogStatus> status();
    [[nodiscard]] GogResult<void> disconnect(std::string_view actor);

    // Ważny token dostępu (odświeżony, gdy do końca zostało < 5 min). Brak konta albo odmowa GOG przy
    // odświeżeniu → gog_auth_required (stan `auth_required`, zdarzenie dla panelu).
    [[nodiscard]] GogResult<infra::SecretValue> access_token();

    // Trwający stan `auth_required` jako zdarzenie dla panelu (events.md §4.8); `since` zmienia się przy
    // każdym przejściu.
    [[nodiscard]] std::optional<api::GogAuthRequiredEvent> auth_required() const;

private:
    struct Tokens {
        infra::SecretValue access;
        infra::SecretValue refresh;
        std::int64_t expires_at = 0;
        std::string user_id;
    };
    struct Pending {
        std::string login_id;
        std::int64_t expires_at = 0;
    };
    enum class Exchange : std::uint8_t { ok, rejected, unavailable };

    [[nodiscard]] Exchange exchange(const std::string& form, Tokens& out);
    [[nodiscard]] std::optional<std::pair<infra::SecretValue, infra::SecretValue>> client() const;
    [[nodiscard]] GogResult<void> save(const Tokens& t, api::GogAccountState state);
    GogResult<void> require_auth(std::string detail);
    void audit(std::string_view actor, std::string_view action);

    infra::GogStore store_;
    infra::AuditStore audit_;
    infra::SecretStore* secrets_;
    GogTransport transport_;
    std::function<std::int64_t()> now_;

    mutable std::mutex mu_;  // pola niżej; brany pod `db_mutex` albo bez niego, nigdy odwrotnie
    std::optional<Pending> pending_;
    std::optional<Tokens> cache_;
    std::optional<api::GogAuthRequiredEvent> auth_required_;
    std::optional<std::string> last_error_;
    std::mutex refresh_mu_;  // jedno odświeżenie naraz; tylko bez `db_mutex`
};

}  // namespace es::srv::gog
