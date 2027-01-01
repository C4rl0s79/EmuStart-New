#pragma once

// Repozytorium kont, urządzeń, tokenów, kodów i zgłoszeń rejestracji (docs/db/server-schema.md „Konta
// i urządzenia”). Tylko zapytania z parametrami (R3-17). Hashe sekretów (SHA-256) przychodzą z warstwy wyżej;
// repozytorium nigdy nie widzi tokenów ani haseł w postaci jawnej. Operacje jednorazowe (zużycie kodu,
// wydanie tokenu z zgłoszenia) są atomowe: warunek w samym UPDATE i sprawdzenie liczby zmienionych wierszy.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::infra {

using domain::Id;
using domain::UnixMs;
using Hash = crypto::Sha256Digest;

struct EnrollCodeRow {
    Id id = 0;
    Id user_id = 0;
    UnixMs expires_at = 0;
    std::optional<UnixMs> used_at;
    std::optional<std::string> vault_transfer;
};

struct PendingRow {
    domain::EnrollPending request;
    Hash poll_hash{};
    std::optional<Id> device_id;
    std::optional<UnixMs> token_issued_at;
};

// Konto w panelu lokalnym: dane konta, `steam_id64` i liczba nieunieważnionych urządzeń.
struct AdminUserRow {
    domain::User user;
    std::optional<std::string> steam_id64;
    int devices = 0;
};

struct EnrollCodeInfoRow {
    Id id = 0;
    Id user_id = 0;
    UnixMs created_at = 0;
    UnixMs expires_at = 0;
    std::optional<UnixMs> used_at;
};

struct AdminDeviceRow {
    domain::DeviceRecord device;
    std::string login;
};

struct AccessTokenRow {
    Id device_id = 0;
    UnixMs expires_at = 0;
};

struct ThrottleRow {
    std::int64_t fails = 0;
    UnixMs window_start = 0;
    UnixMs blocked_until = 0;
    std::int64_t block_level = 0;
};

class AccountStore {
public:
    explicit AccountStore(Database& db) noexcept : db_(&db) {}

    // ---------------------------------------------------------------------------------------------- konta
    [[nodiscard]] DbResult<Id> create_user(std::string_view login, std::string_view pw_hash,
                                           api::UserRole role, UnixMs now);
    [[nodiscard]] DbResult<std::optional<domain::User>> find_user(Id id);
    [[nodiscard]] DbResult<std::optional<std::pair<domain::User, std::string>>> find_user_by_login(
        std::string_view login);  // (konto, pw_hash)
    [[nodiscard]] DbResult<void> set_password(Id user_id, std::string_view pw_hash);
    [[nodiscard]] DbResult<void> set_disabled(Id user_id, std::optional<UnixMs> disabled_at);

    // -------------------------------------------------------------------- panel lokalny (ADR 0019)
    // shortcut: najwyżej `limit` pozycji bez kursora (`next_cursor = null`); kursor, gdy pomiar pokaże
    // potrzebę.
    [[nodiscard]] DbResult<std::vector<AdminUserRow>> admin_users(std::size_t limit);
    [[nodiscard]] DbResult<std::optional<AdminUserRow>> admin_user(Id id);
    [[nodiscard]] DbResult<void> set_role(Id user_id, api::UserRole role);
    // UNIQUE: `steam_id64` innego konta → `constraint`.
    [[nodiscard]] DbResult<void> set_steam_id(Id user_id, const std::optional<std::string>& steam_id64);
    // Kaskadowo urządzenia, tokeny, kody i zgłoszenia konta. false = brak konta.
    [[nodiscard]] DbResult<bool> delete_user(Id user_id);
    [[nodiscard]] DbResult<std::int64_t> count_active_admins();
    // Nieużyte i nieprzeterminowane kody (bez treści: w bazie jest tylko hash).
    [[nodiscard]] DbResult<std::vector<EnrollCodeInfoRow>> active_enroll_codes(UnixMs now);
    // Usuwa niewykorzystany kod. false = brak albo już użyty.
    [[nodiscard]] DbResult<bool> revoke_enroll_code(Id code_id);
    // Usuwa niewykorzystane kody danego użytkownika utworzone przez `created_by`.
    [[nodiscard]] DbResult<int> revoke_user_enroll_codes(Id user_id, std::string_view created_by);
    [[nodiscard]] DbResult<std::vector<AdminDeviceRow>> admin_devices(std::optional<Id> user_id,
                                                                      std::optional<api::DeviceState> state,
                                                                      std::size_t limit);

    // ------------------------------------------------------------------------------------------ urządzenia
    // `token_hash` może być pusty (urządzenie z zatwierdzonego zgłoszenia przed pierwszym `poll`).
    [[nodiscard]] DbResult<Id> create_device(Id user_id, std::string_view name,
                                             const std::optional<Hash>& token_hash, UnixMs now);
    [[nodiscard]] DbResult<std::optional<domain::DeviceRecord>> find_device(Id id);
    [[nodiscard]] DbResult<std::optional<domain::DeviceRecord>> find_device_by_token(const Hash& token_hash);
    [[nodiscard]] DbResult<std::vector<domain::DeviceRecord>> list_devices(Id user_id);
    [[nodiscard]] DbResult<void> set_device_token(Id device_id, const Hash& token_hash);
    [[nodiscard]] DbResult<void> touch_device(Id device_id, UnixMs now);
    // Stan `revoked` + `revoked_at`; trigger usuwa tokeny dostępu. false = brak urządzenia.
    [[nodiscard]] DbResult<bool> revoke_device(Id device_id, UnixMs now);

    // ---------------------------------------------------------------------------------------- tokeny dostępu
    [[nodiscard]] DbResult<void> insert_access_token(const Hash& token_hash, Id device_id, UnixMs expires_at);
    [[nodiscard]] DbResult<std::optional<AccessTokenRow>> find_access_token(const Hash& token_hash);
    [[nodiscard]] DbResult<void> delete_access_token(const Hash& token_hash);
    [[nodiscard]] DbResult<int> delete_expired_access_tokens(UnixMs now);

    // ---------------------------------------------------------------------------------------- kody
    // rejestracji
    [[nodiscard]] DbResult<Id> insert_enroll_code(
        const Hash& code_hash, Id user_id, std::string_view created_by, UnixMs now, UnixMs expires_at,
        const std::optional<std::string>& vault_transfer = std::nullopt);
    [[nodiscard]] DbResult<std::optional<EnrollCodeRow>> find_enroll_code(const Hash& code_hash);
    // Atomowo: tylko nieużyty i nieprzeterminowany kod. false = ktoś zużył go wcześniej albo wygasł.
    [[nodiscard]] DbResult<bool> use_enroll_code(Id code_id, UnixMs now);

    // ------------------------------------------------------------------------------------ zgłoszenia
    // rejestracji
    [[nodiscard]] DbResult<Id> insert_pending(Id user_id, std::string_view device_name, const Hash& poll_hash,
                                              std::string_view peer_addr, api::NetworkZone zone, UnixMs now,
                                              UnixMs expires_at);
    [[nodiscard]] DbResult<std::optional<PendingRow>> find_pending(Id id);
    [[nodiscard]] DbResult<std::vector<PendingRow>> list_open_pending(UnixMs now);
    [[nodiscard]] DbResult<std::int64_t> count_open_pending(std::optional<Id> user_id, UnixMs now);
    // Atomowo: tylko nierozstrzygnięte i nieprzeterminowane. false = już rozstrzygnięte albo wygasłe.
    [[nodiscard]] DbResult<bool> decide_pending(Id id, bool allow, std::string_view decided_by,
                                                std::optional<Id> device_id, UnixMs now);
    // Atomowo: token urządzenia ze zgłoszenia wydawany tylko raz. false = już wydany.
    [[nodiscard]] DbResult<bool> mark_token_issued(Id id, UnixMs now);

    // --------------------------------------------------------------------------------------- limity prób
    [[nodiscard]] DbResult<ThrottleRow> throttle(api::NetworkZone zone, std::string_view addr,
                                                 std::string_view login);
    [[nodiscard]] DbResult<void> put_throttle(api::NetworkZone zone, std::string_view addr,
                                              std::string_view login, const ThrottleRow& row);
    // Wiersze z blokadą i oknem zakończonymi najpóźniej w `cutoff` (audyt 2026-12-01 pkt 1); zwraca liczbę.
    [[nodiscard]] DbResult<int> delete_stale_throttle(UnixMs cutoff);
    [[nodiscard]] DbResult<void> clear_throttle(api::NetworkZone zone, std::string_view addr,
                                                std::string_view login);

    [[nodiscard]] Database& db() noexcept { return *db_; }

    // Sesje gry urządzenia (C-9): nowy (device_id, client_session_id) dodaje czas do `user_game_stats` w tej
    // samej transakcji, powtórzony niczego nie zmienia. Zwraca id wszystkich przyjętych (także wcześniej).
    [[nodiscard]] DbResult<std::vector<std::int64_t>> add_play_sessions(
        Id device_id, Id user_id, const std::vector<api::PlaySession>& sessions);

private:
    Database* db_;
};

}  // namespace es::srv::infra
