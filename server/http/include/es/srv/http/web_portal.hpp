#pragma once

// Strona serwera pod nazwą tunelu (6b-16; EmustartNXT `webportal.py`). Kolejność: logowanie Google → przy
// nowym zaproszonym adresie założenie konta (nazwa i hasło) → link `esn-enroll:` i QR, które potwierdzają
// urządzenie. Wołana pod blokadą bazy; zapytanie do Google i Argon2 idą w `DbLock::unlocked`. Sesje żyją w
// pamięci (restart serwera wylogowuje), kluczem jest skrót tokenu z ciasteczka.

#include "es/net/public_https.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/http/http.hpp"
#include "es/srv/infra/account_store.hpp"
#include "es/srv/infra/audit_store.hpp"
#include "es/srv/infra/secret_store.hpp"
#include "es/srv/infra/web_store.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::http {

struct WebPortalConfig {
    std::string host;  // `public.tunnel_host`; pusty = strona wyłączona
    // Link dla urządzenia z jednorazowym kodem (`esn-enroll:…`).
    std::function<std::string(std::string_view code)> enroll_uri;
    std::filesystem::path clients_dir;  // wydania klienta (`find_client_release`); brak = bez przycisku
};

struct GoogleIdentity {
    std::string sub;
    std::string email;  // małymi literami
};

// Pola tokenu tożsamości z punktu wymiany Google (połączenie TLS bezpośrednio z Google, więc bez podpisu:
// OpenID Connect Core §3.1.3.7 pkt 6): wydawca, odbiorca, termin, `nonce`, potwierdzony e-mail.
[[nodiscard]] std::expected<GoogleIdentity, std::string> google_identity(std::string_view id_token,
                                                                         std::string_view client_id,
                                                                         std::string_view nonce,
                                                                         app::UnixMs now);

// `text` jako kod QR w SVG; pusty, gdy za długi.
[[nodiscard]] std::string qr_svg(const std::string& text);

class WebPortal {
public:
    using Transport = std::function<net::NetResult<net::Response>(const net::PublicRequest&)>;

    WebPortal(app::AuthService& auth, infra::AccountStore& accounts, infra::SecretStore& secrets,
              Transport google, std::function<app::UnixMs()> now);

    // Tylko gdy żaden `TlsServer` nie działa.
    void configure(WebPortalConfig config) { config_ = std::move(config); }

    // Czy żądanie należy do strony: nazwa tunelu, strefa publiczna i ścieżka spoza `/api/`.
    [[nodiscard]] bool handles(const bhttp::request_header<>& request, const Context& ctx) const;
    [[nodiscard]] Response handle(const Request& request, const Context& ctx,
                                  std::optional<FileSlice>* stream = nullptr);

    // Panel lokalny. Zaproszenie: 30 dni, zwraca link; `login` = połączenie z istniejącym kontem.
    [[nodiscard]] app::AuthResult<api::WebAdminState> admin_state();
    [[nodiscard]] app::AuthResult<api::WebInviteCreated> invite(const api::WebInviteCreate& invite,
                                                                std::string_view actor);
    [[nodiscard]] app::AuthResult<void> delete_invite(app::Id id, std::string_view actor);
    [[nodiscard]] app::AuthResult<void> unlink(app::Id user_id, std::string_view actor);

    [[nodiscard]] infra::WebStore& store() noexcept { return web_; }
    [[nodiscard]] bool google_ready() const;
    [[nodiscard]] std::string redirect_uri() const;  // do wpisania w Google Cloud; pusty bez nazwy tunelu
    [[nodiscard]] std::string enroll_uri(std::string_view code) const {
        return config_.enroll_uri ? config_.enroll_uri(code) : std::string{};
    }

    static constexpr std::size_t kMaxBody = 4096;

private:
    struct Session {
        GoogleIdentity who;
        app::Id user_id = 0;  // 0 = zalogowany gość bez konta (`/web/account`)
        app::UnixMs expires = 0;
        app::UnixMs fresh_until = 0;  // zmiana hasła tylko krótko po logowaniu Google
        app::Id last_code = 0;        // nowy link unieważnia poprzedni niewykorzystany
    };
    using SessionMap = std::map<std::string, Session, std::less<>>;

    [[nodiscard]] Response start_google(const Request& req, std::string_view query);
    [[nodiscard]] Response google_callback(const Request& req, std::string_view query, const app::Peer& peer);
    [[nodiscard]] Response post(const Request& req, std::string_view path, const app::Peer& peer);
    [[nodiscard]] Response create_account(const std::string& key, const Request& req);
    [[nodiscard]] Response change_password(const Session& session, const Request& req);
    [[nodiscard]] Response new_code(Session& session);
    [[nodiscard]] Response me(const Request& req, std::string_view query);
    [[nodiscard]] Response download(const Request& req, std::optional<FileSlice>* stream,
                                    std::string_view platform);

    // Ważna sesja z ciasteczka; konto wyłączone, usunięte albo odłączone od Google kończy ją od razu.
    [[nodiscard]] SessionMap::iterator session_of(const Request& req);
    void purge();
    // Kończy sesję razem z jej niewykorzystanym linkiem dla urządzenia; false = błąd bazy.
    [[nodiscard]] bool end_session(const SessionMap::iterator& it);
    [[nodiscard]] bool audit(std::string_view action, std::optional<app::Id> user_id,
                             std::string_view actor = "web");

    app::AuthService* auth_;
    infra::AccountStore* accounts_;
    infra::SecretStore* secrets_;
    infra::WebStore web_;
    infra::AuditStore audit_;
    Transport google_;
    std::function<app::UnixMs()> now_;
    WebPortalConfig config_;
    SessionMap sessions_;  // SHA-256 tokenu (hex) → sesja
    int asking_google_ = 0;
};

}  // namespace es::srv::http
