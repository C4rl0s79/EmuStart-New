#pragma once

// Uwierzytelnianie urządzeń i kont (ADR 0006, 0018, 0019; THREAT-MODEL T-01…T-06, T-09, R3-06…R3-08).
// Bez HTTP: warstwa http (3b-2) i panel lokalny (3d-2) wołają te operacje z danymi wejścia po walidacji DTO.
// Zasady:
//  - każdy błąd uwierzytelnienia to jedno `unauthorized` (nie zdradza, czy konto lub kod istnieje);
//  - limit prób sprawdzany PRZED haszowaniem; nieznany login haszuje atrapę (stały czas, T-04);
//  - 20 błędów w 10 min na adres, na login i na kod → blokada 30 min (`rate_limited`); w strefie publicznej
//  każda
//    kolejna blokada dwa razy dłuższa;
//  - sekrety (tokeny, `poll_secret`, kody) przechowywane jako SHA-256, porównywane w stałym czasie;
//  - uwierzytelnienie żądania czyta stan urządzenia i konta przy każdym wywołaniu (R3-07, bez pamięci
//  podręcznej).

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/api/errors.hpp"
#include "es/srv/app/password.hpp"
#include "es/srv/infra/account_store.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::app {

using domain::Id;
using domain::UnixMs;

template <class T>
using AuthResult = std::expected<T, api::ErrorCode>;

struct Peer {
    api::NetworkZone zone = api::NetworkZone::private_;
    std::string addr;  // adres źródłowy po kanonizacji (3b-2)
};

struct AuthConfig {
    std::string server_id;                    // 32 znaki hex
    bool allow_public_enroll = false;         // rejestracja w strefie publicznej (ADR 0007)
    UnixMs enroll_ttl_ms = 10LL * 60 * 1000;  // kod i zgłoszenie
    UnixMs access_ttl_ms = 60LL * 60 * 1000;  // access_token
    int max_fails = 20;                       // w oknie
    UnixMs fail_window_ms = 10LL * 60 * 1000;
    UnixMs block_ms = 30LL * 60 * 1000;
    UnixMs max_block_ms = 24LL * 60 * 60 * 1000;  // górna granica podwajania w strefie publicznej
    std::int64_t max_pending_per_user = 8;
    std::int64_t max_pending_total = 32;
    int poll_interval_s = 5;
};

struct Principal {
    domain::User user;
    domain::DeviceRecord device;
    UnixMs token_expires_at = 0;
};

// Stan urządzenia dla długich połączeń (WebSocket), sprawdzany bez tokenu.
enum class DeviceAccess { active, revoked, denied };

struct EnrollCode {
    std::string code;  // 13 znaków Crockford base32; pokazywany raz w panelu
    UnixMs expires_at = 0;
    Id id = 0;
};

class AuthService {
public:
    // `now` podaje czas w ms UTC (w testach sterowany).
    AuthService(infra::AccountStore& store, PasswordHasher& hasher, AuthConfig config,
                std::function<UnixMs()> now);

    // -------------------------------------------------------------------- panel lokalny (ADR 0019, T-08)
    [[nodiscard]] AuthResult<Id> create_user(std::string_view login, std::string_view password,
                                             api::UserRole role);
    [[nodiscard]] AuthResult<void> set_password(Id user_id, std::string_view password);
    // Sam skrót: przed transakcją, bo haszowanie zwalnia blokadę bazy (`UnlockedHasher`).
    [[nodiscard]] AuthResult<std::string> hash_password(std::string_view password);
    [[nodiscard]] AuthResult<void> set_disabled(Id user_id, bool disabled);
    // `ttl_ms` puste = `AuthConfig::enroll_ttl_ms`.
    [[nodiscard]] AuthResult<EnrollCode> create_enroll_code(
        Id user_id, std::string_view created_by, std::optional<UnixMs> ttl_ms = std::nullopt,
        const std::optional<std::string>& vault_transfer = std::nullopt);

    // ------------------------------------------------------------------------------- API sieciowe
    [[nodiscard]] AuthResult<api::EnrollResponse> enroll(const api::EnrollRequest& req, const Peer& peer);
    [[nodiscard]] AuthResult<api::EnrollResponse> poll(const api::EnrollPollRequest& req, const Peer& peer);
    [[nodiscard]] AuthResult<api::TokenResponse> issue_access_token(std::string_view device_token,
                                                                    const Peer& peer);
    [[nodiscard]] AuthResult<Principal> authenticate(std::string_view access_token);
    // `revoked`: urządzenie unieważnione albo usunięte; `denied`: konto wyłączone lub inny powód odmowy.
    [[nodiscard]] AuthResult<DeviceAccess> device_access(Id device_id);
    [[nodiscard]] AuthResult<void> logout(std::string_view access_token);
    // Sprzątanie okresowe (audyt 2026-12-01 pkt 1 i 3): wygasłe tokeny dostępu i wiersze limitów prób,
    // których blokada i okno minęły dawniej niż `max(fail_window_ms, max_block_ms)` (eskalacja blokad zostaje
    // na ten czas).
    [[nodiscard]] AuthResult<void> purge_expired();
    // Po (prze)ładowaniu konfiguracji; tylko gdy żaden `TlsServer` nie działa.
    void set_allow_public_enroll(bool allow) noexcept { config_.allow_public_enroll = allow; }

    // -------------------------------------------------------- zatwierdzanie (admin w kliencie albo panel)
    [[nodiscard]] AuthResult<std::vector<api::EnrollRequestInfo>> list_pending();
    [[nodiscard]] AuthResult<void> decide(Id request_id, bool allow, std::string_view decided_by);
    [[nodiscard]] AuthResult<void> revoke_device(Id device_id);
    // Urządzenia konta (`GET /devices`) i unieważnienie własnego (`DELETE /devices/{id}`): cudze i
    // nieistniejące dają ten sam `not_found`.
    [[nodiscard]] AuthResult<std::vector<domain::DeviceRecord>> list_devices(Id user_id);
    [[nodiscard]] AuthResult<void> revoke_own_device(Id user_id, Id device_id);

    // `POST /me/sessions` (C-9): koniec ≥ początek, czas ≤ 7 dni, koniec ≤ teraz + 5 min; powtórki
    // przyjmowane bez ponownego liczenia.
    [[nodiscard]] std::expected<std::vector<Id>, api::ApiError> record_play_sessions(
        const Principal& who, const std::vector<api::PlaySession>& sessions);

    // Hasło zalogowanego gracza przed nieodwracalną zmianą; ten sam licznik nieudanych prób co logowanie.
    // Złe hasło = `forbidden`, bo sesja jest dalej ważna.
    [[nodiscard]] AuthResult<void> confirm_password(const Principal& who, std::string_view password,
                                                    const Peer& peer);

    // Licznik nieudanych prób adresu, wspólny z rejestracją i tokenami (strona serwera).
    [[nodiscard]] AuthResult<bool> is_blocked(const Peer& peer) { return blocked(peer, keys_for(peer, {})); }
    [[nodiscard]] AuthResult<void> note_failure(const Peer& peer) {
        return record_failure(peer, keys_for(peer, {}));
    }

private:
    struct Key {
        std::string addr;
        std::string login;
    };
    // Konto o tym loginie i haśle albo nic; stan konta czytany ponownie po haszowaniu.
    [[nodiscard]] AuthResult<std::optional<domain::User>> verified_user(std::string_view login,
                                                                        std::string_view password);
    [[nodiscard]] AuthResult<bool> blocked(const Peer& peer, const std::vector<Key>& keys);
    [[nodiscard]] AuthResult<void> record_failure(const Peer& peer, const std::vector<Key>& keys);
    [[nodiscard]] static std::vector<Key> keys_for(const Peer& peer, std::string_view login,
                                                   std::string_view code_key = {});

    infra::AccountStore* store_;
    PasswordHasher* hasher_;
    AuthConfig config_;
    std::function<UnixMs()> now_;
    std::string dummy_hash_;
};

// Format tokenów (ADR 0006, C-25).
[[nodiscard]] bool valid_password(std::string_view password) noexcept;  // 12..256 punktów kodowych, bez NUL
[[nodiscard]] std::string generate_enroll_code();                       // 13 znaków Crockford base32

}  // namespace es::srv::app
