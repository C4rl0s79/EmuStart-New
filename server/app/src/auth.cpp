#include "es/srv/app/auth.hpp"

#include "es/crypto/ct.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace es::srv::app {

namespace {

using api::ErrorCode;
using infra::Hash;

constexpr std::string_view kDeviceTokenPrefix = "esd_";
constexpr std::string_view kAccessTokenPrefix = "esa_";
constexpr std::string_view kAtrapa = "atrapa-hasla-dla-stalego-czasu";  // skipcq: SCT-A000
constexpr std::string_view kCrockford = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

Hash sha(std::string_view s) {
    return crypto::sha256(s);
}

std::string token(std::string_view prefix) {
    auto body = crypto::random_token(32);
    if (!body) {
        throw std::runtime_error("CSPRNG niedostępny");
    }
    return std::string(prefix) + *body;
}

ErrorCode db_error(const infra::DbError& e) {
    return e.code == infra::DbErrc::constraint ? ErrorCode::conflict : ErrorCode::internal;
}

// Wynik DbResult → AuthResult (błąd bazy to `internal`, naruszenie ograniczenia `conflict`). `var` to nazwa
// deklarowanej zmiennej, więc nie może stać w nawiasie.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define ES_DB(var, expr)                               \
    auto var = (expr);                                 \
    if (!var) {                                        \
        return std::unexpected(db_error(var.error())); \
    }

#define ES_OK(expr)                                  \
    do {                                             \
        if (auto&& es_ok_r = (expr); !es_ok_r) {     \
            return std::unexpected(es_ok_r.error()); \
        }                                            \
    } while (false)
// NOLINTEND(bugprone-macro-parentheses)

std::size_t code_points(std::string_view s) noexcept {
    return static_cast<std::size_t>(
        std::ranges::count_if(s, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
}

bool valid_login(std::string_view s) noexcept {
    return s.size() >= 3 && s.size() <= 32 && std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
           });
}

}  // namespace

bool valid_password(std::string_view password) noexcept {
    const std::size_t n = code_points(password);
    return n >= 12 && n <= 256 && password.find('\0') == std::string_view::npos;
}

std::string generate_enroll_code() {
    // 65 bitów: 9 losowych bajtów (72 bity), z których brane jest 13 × 5 bitów.
    auto bytes = crypto::random_bytes(9);
    if (!bytes) {
        throw std::runtime_error("CSPRNG niedostępny");
    }
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    std::size_t i = 0;
    while (out.size() < 13) {
        if (bits < 5) {
            acc = (acc << 8U) | (*bytes)[i++];
            bits += 8;
        }
        bits -= 5;
        out.push_back(kCrockford[(acc >> static_cast<unsigned>(bits)) & 0x1FU]);
    }
    return out;
}

AuthService::AuthService(infra::AccountStore& store, PasswordHasher& hasher, AuthConfig config,
                         std::function<UnixMs()> now)
    : store_(&store), hasher_(&hasher), config_(std::move(config)), now_(std::move(now)) {
    // Atrapa: weryfikacja dla nieznanego loginu kosztuje tyle samo co prawdziwa (T-04).
    // Stała treść bez znaczenia, nie hasło żadnego konta.
    dummy_hash_ = hasher_->hash(kAtrapa);
}

// ------------------------------------------------------------------------------------------- limity prób
std::vector<AuthService::Key> AuthService::keys_for(const Peer& peer, std::string_view login,
                                                    std::string_view code_key) {
    std::vector<Key> keys{{peer.addr, ""}};  // adres
    if (!login.empty()) {
        keys.push_back({"*", std::string(login)});  // login z dowolnego adresu (T-05)
    }
    if (!code_key.empty()) {
        keys.push_back({"code", std::string(code_key)});  // kod z dowolnego adresu (R3-06)
    }
    return keys;
}

AuthResult<bool> AuthService::blocked(const Peer& peer, const std::vector<Key>& keys) {
    const UnixMs now = now_();
    for (const Key& k : keys) {
        ES_DB(row, store_->throttle(peer.zone, k.addr, k.login));
        if (row->blocked_until > now) {
            return true;
        }
    }
    return false;
}

AuthResult<void> AuthService::record_failure(const Peer& peer, const std::vector<Key>& keys) {
    const UnixMs now = now_();
    for (const Key& k : keys) {
        ES_DB(row, store_->throttle(peer.zone, k.addr, k.login));
        infra::ThrottleRow r = *row;
        if (now - r.window_start > config_.fail_window_ms) {
            r.window_start = now;
            r.fails = 0;
        }
        if (++r.fails >= config_.max_fails) {
            // Strefa publiczna: każda kolejna blokada dwa razy dłuższa, najwyżej 24 h (ADR 0007).
            const UnixMs factor = peer.zone == api::NetworkZone::public_
                                      ? (UnixMs{1} << std::min<std::int64_t>(r.block_level, 16))
                                      : 1;
            r.blocked_until = now + std::min(config_.block_ms * factor, config_.max_block_ms);
            r.block_level += 1;
            r.fails = 0;
            r.window_start = now;
        }
        ES_DB(put, store_->put_throttle(peer.zone, k.addr, k.login, r));
    }
    return {};
}

// ------------------------------------------------------------------------------------------ panel lokalny
AuthResult<Id> AuthService::create_user(std::string_view login, std::string_view password,
                                        api::UserRole role) {
    if (!valid_login(login) || !valid_password(password)) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    const std::string h = hasher_->hash(password);
    ES_DB(id, store_->create_user(login, h, role, now_()));
    return *id;
}

AuthResult<std::string> AuthService::hash_password(std::string_view password) {
    if (!valid_password(password)) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    return hasher_->hash(password);
}

AuthResult<void> AuthService::set_password(Id user_id, std::string_view password) {
    if (!valid_password(password)) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    ES_DB(user, store_->find_user(user_id));
    if (!*user) {
        return std::unexpected(ErrorCode::not_found);
    }
    ES_DB(done, store_->set_password(user_id, hasher_->hash(password)));
    return {};
}

AuthResult<void> AuthService::set_disabled(Id user_id, bool disabled) {
    ES_DB(user, store_->find_user(user_id));
    if (!*user) {
        return std::unexpected(ErrorCode::not_found);
    }
    // Trigger users_disable_tokens usuwa tokeny dostępu urządzeń konta w tej samej transakcji (R3-07).
    ES_DB(done, store_->set_disabled(user_id, disabled ? std::optional<UnixMs>(now_()) : std::nullopt));
    return {};
}

AuthResult<EnrollCode> AuthService::create_enroll_code(Id user_id, std::string_view created_by,
                                                       std::optional<UnixMs> ttl_ms,
                                                       const std::optional<std::string>& vault_transfer) {
    ES_DB(user, store_->find_user(user_id));
    if (!*user || (*user)->disabled()) {
        return std::unexpected(ErrorCode::not_found);
    }
    if (created_by == "client") {
        ES_DB(revoked, store_->revoke_user_enroll_codes(user_id, created_by));
    }
    const UnixMs expires = now_() + ttl_ms.value_or(config_.enroll_ttl_ms);
    for (int attempt = 0; attempt < 3; ++attempt) {  // kolizja hashy 65-bitowych kodów praktycznie niemożliwa
        std::string code = generate_enroll_code();
        auto id = store_->insert_enroll_code(sha(code), user_id, created_by, now_(), expires, vault_transfer);
        if (id) {
            return EnrollCode{std::move(code), expires, *id};
        }
        if (id.error().code != infra::DbErrc::constraint) {
            return std::unexpected(ErrorCode::internal);
        }
    }
    return std::unexpected(ErrorCode::internal);
}

AuthResult<std::optional<domain::User>> AuthService::verified_user(std::string_view login,
                                                                   std::string_view password) {
    ES_DB(found, store_->find_user_by_login(login));
    if (!found->has_value()) {
        static_cast<void>(hasher_->verify(dummy_hash_, password));  // stały czas dla nieznanego loginu
        return std::nullopt;
    }
    const auto& [user, pw_hash] = found->value();
    if (!hasher_->verify(pw_hash, password) || user.disabled()) {
        return std::nullopt;
    }
    // Weryfikacja mogła trwać bez blokady bazy (`UnlockedHasher`): konto mogło zostać w tym czasie
    // wyłączone, usunięte albo dostać nowe hasło (AUTH-001).
    ES_DB(again, store_->find_user_by_login(login));
    if (!again->has_value() || again->value().first.id != user.id || again->value().first.disabled() ||
        again->value().second != pw_hash) {
        return std::nullopt;
    }
    return again->value().first;
}

AuthResult<void> AuthService::confirm_password(const Principal& who, std::string_view password,
                                               const Peer& peer) {
    const std::vector<Key> keys = keys_for(peer, who.user.login);
    const auto is_blocked = blocked(peer, keys);
    if (!is_blocked) {
        return std::unexpected(is_blocked.error());
    }
    if (*is_blocked) {
        return std::unexpected(ErrorCode::rate_limited);
    }
    const auto user = verified_user(who.user.login, password);
    if (!user) {
        return std::unexpected(user.error());
    }
    if (!*user || (*user)->id != who.user.id) {
        ES_OK(record_failure(peer, keys));
        return std::unexpected(ErrorCode::forbidden);
    }
    return {};
}

// --------------------------------------------------------------------------------------------- rejestracja
AuthResult<api::EnrollResponse> AuthService::enroll(const api::EnrollRequest& req, const Peer& peer) {
    // Z internetu wystarcza kod wydany zalogowanemu (6b-16); login i hasło tylko za zgodą w konfiguracji.
    const bool code_only = req.enroll_code && req.login.empty() && req.password.empty();
    if (peer.zone == api::NetworkZone::public_ && !config_.allow_public_enroll && !code_only) {
        return std::unexpected(ErrorCode::forbidden);
    }
    const std::string code_key = req.enroll_code ? crypto::to_hex(sha(*req.enroll_code)) : std::string{};
    const std::vector<Key> keys = keys_for(peer, req.login, code_key);
    const auto is_blocked = blocked(peer, keys);
    if (!is_blocked) {
        return std::unexpected(is_blocked.error());
    }
    if (*is_blocked) {
        return std::unexpected(ErrorCode::rate_limited);
    }
    const auto fail = [&]() -> AuthResult<api::EnrollResponse> {
        ES_OK(record_failure(peer, keys));
        return std::unexpected(ErrorCode::unauthorized);
    };

    Id user_id = 0;
    if (code_only) {
        // Sam kod (6b-16): 65 bitów, jednorazowy i z terminem, konto zapisane przy jego tworzeniu.
        ES_DB(code, store_->find_enroll_code(sha(*req.enroll_code)));
        if (!*code) {
            return fail();
        }
        ES_DB(owner, store_->find_user((*code)->user_id));
        if (!*owner || (*owner)->disabled()) {
            return fail();
        }
        user_id = (*owner)->id;
    } else {
        const auto user = verified_user(req.login, req.password);
        if (!user) {
            return std::unexpected(user.error());
        }
        if (!*user) {
            return fail();
        }
        user_id = (*user)->id;
    }
    const UnixMs now = now_();

    if (req.enroll_code) {
        ES_DB(code, store_->find_enroll_code(sha(*req.enroll_code)));
        if (!*code || (*code)->user_id != user_id || (*code)->used_at || (*code)->expires_at <= now) {
            return fail();
        }
        std::optional<api::VaultBox> vault_transfer;
        if ((*code)->vault_transfer) {
            const auto parsed = api::parse_vault_box(*(*code)->vault_transfer);
            if (!parsed) {
                return std::unexpected(ErrorCode::internal);
            }
            vault_transfer = *parsed;
        }
        auto tx = store_->db().begin();
        if (!tx) {
            return std::unexpected(ErrorCode::internal);
        }
        ES_DB(used, store_->use_enroll_code((*code)->id, now));
        if (!*used) {
            return fail();  // równoległe zużycie tego samego kodu
        }
        const std::string device_token = token(kDeviceTokenPrefix);
        ES_DB(device_id, store_->create_device(user_id, req.device_name, sha(device_token), now));
        if (!tx->commit()) {
            return std::unexpected(ErrorCode::internal);
        }
        if (!req.login.empty()) {
            ES_DB(cleared, store_->clear_throttle(peer.zone, "*", req.login));
        }
        api::EnrollResponse res;
        res.state = api::EnrollState::approved;
        res.server_id = config_.server_id;
        res.device_id = *device_id;
        res.device_token = device_token;
        res.vault_transfer = std::move(vault_transfer);
        return res;
    }

    // Bez kodu: zgłoszenie do zatwierdzenia (T-03: limity liczby oczekujących).
    ES_DB(mine, store_->count_open_pending(user_id, now));
    ES_DB(all, store_->count_open_pending(std::nullopt, now));
    if (*mine >= config_.max_pending_per_user || *all >= config_.max_pending_total) {
        return std::unexpected(ErrorCode::rate_limited);
    }
    auto poll_secret = crypto::random_token(32);
    if (!poll_secret) {
        return std::unexpected(ErrorCode::internal);
    }
    const UnixMs expires = now + config_.enroll_ttl_ms;
    ES_DB(pending_id, store_->insert_pending(user_id, req.device_name, sha(*poll_secret), peer.addr,
                                             peer.zone, now, expires));
    api::EnrollResponse res;
    res.state = api::EnrollState::pending;
    res.server_id = config_.server_id;
    res.enroll_id = *pending_id;
    res.poll_secret = std::move(*poll_secret);
    res.poll_interval_s = config_.poll_interval_s;
    res.expires_at = expires;
    return res;
}

AuthResult<api::EnrollResponse> AuthService::poll(const api::EnrollPollRequest& req, const Peer& peer) {
    const std::vector<Key> keys = keys_for(peer, {});
    const auto is_blocked = blocked(peer, keys);
    if (!is_blocked) {
        return std::unexpected(is_blocked.error());
    }
    if (*is_blocked) {
        return std::unexpected(ErrorCode::rate_limited);
    }
    ES_DB(row, store_->find_pending(req.enroll_id));
    const Hash given = sha(req.poll_secret);
    if (!*row || !crypto::ct_equal(std::span<const std::uint8_t>(given),
                                   std::span<const std::uint8_t>((*row)->poll_hash))) {
        ES_OK(record_failure(peer, keys));
        return std::unexpected(ErrorCode::unauthorized);
    }
    const UnixMs now = now_();
    api::EnrollResponse res;
    res.server_id = config_.server_id;
    res.enroll_id = req.enroll_id;
    res.state = domain::enroll_state((*row)->request, now);
    if (res.state != api::EnrollState::approved || !(*row)->device_id) {
        if (res.state == api::EnrollState::approved) {
            res.state = api::EnrollState::denied;  // niemożliwe: zatwierdzenie zawsze tworzy urządzenie
        }
        return res;
    }
    const Id device_id = *(*row)->device_id;
    res.device_id = device_id;
    auto tx = store_->db().begin();
    if (!tx) {
        return std::unexpected(ErrorCode::internal);
    }
    ES_DB(first, store_->mark_token_issued(req.enroll_id, now));
    if (*first) {  // token urządzenia tylko przy pierwszym odczycie po zatwierdzeniu (R3-06)
        const std::string device_token = token(kDeviceTokenPrefix);
        ES_DB(set, store_->set_device_token(device_id, sha(device_token)));
        res.device_token = device_token;
    }
    if (!tx->commit()) {
        return std::unexpected(ErrorCode::internal);
    }
    return res;
}

AuthResult<api::TokenResponse> AuthService::issue_access_token(std::string_view device_token,
                                                               const Peer& peer) {
    const std::vector<Key> keys = keys_for(peer, {});
    const auto is_blocked = blocked(peer, keys);
    if (!is_blocked) {
        return std::unexpected(is_blocked.error());
    }
    if (*is_blocked) {
        return std::unexpected(ErrorCode::rate_limited);
    }
    const auto fail = [&]() -> AuthResult<api::TokenResponse> {
        ES_OK(record_failure(peer, keys));
        return std::unexpected(ErrorCode::unauthorized);
    };
    if (!device_token.starts_with(kDeviceTokenPrefix)) {
        return fail();
    }
    ES_DB(device, store_->find_device_by_token(sha(device_token)));
    if (!*device) {
        return fail();
    }
    ES_DB(user, store_->find_user((*device)->user_id));
    if (!*user || !domain::can_issue_access_token(**device, **user)) {
        return fail();
    }
    const UnixMs now = now_();
    const std::string access = token(kAccessTokenPrefix);
    const UnixMs expires = now + config_.access_ttl_ms;
    ES_DB(stored, store_->insert_access_token(sha(access), (*device)->id, expires));
    ES_DB(touched, store_->touch_device((*device)->id, now));
    api::TokenResponse res;
    res.access_token = access;
    res.zone = peer.zone;
    res.expires_at = expires;
    res.device_id = (*device)->id;
    res.user = domain::to_dto(**user);
    return res;
}

AuthResult<Principal> AuthService::authenticate(std::string_view access_token) {
    if (!access_token.starts_with(kAccessTokenPrefix)) {
        return std::unexpected(ErrorCode::unauthorized);
    }
    ES_DB(row, store_->find_access_token(sha(access_token)));
    if (!*row || (*row)->expires_at <= now_()) {
        return std::unexpected(ErrorCode::unauthorized);
    }
    // Stan urządzenia i konta czytany przy każdym żądaniu (R3-07, bez pamięci podręcznej).
    ES_DB(device, store_->find_device((*row)->device_id));
    if (!*device) {
        return std::unexpected(ErrorCode::unauthorized);
    }
    ES_DB(user, store_->find_user((*device)->user_id));
    if (!*user || !domain::can_issue_access_token(**device, **user)) {
        return std::unexpected(ErrorCode::unauthorized);
    }
    return Principal{**user, **device, (*row)->expires_at};
}

AuthResult<DeviceAccess> AuthService::device_access(Id device_id) {
    ES_DB(device, store_->find_device(device_id));
    if (!*device || (*device)->state == api::DeviceState::revoked || (*device)->revoked_at) {
        return DeviceAccess::revoked;
    }
    ES_DB(user, store_->find_user((*device)->user_id));
    return *user && domain::can_issue_access_token(**device, **user) ? DeviceAccess::active
                                                                     : DeviceAccess::denied;
}

AuthResult<void> AuthService::logout(std::string_view access_token) {
    ES_DB(done, store_->delete_access_token(sha(access_token)));
    return {};
}

AuthResult<void> AuthService::purge_expired() {
    const UnixMs now = now_();
    ES_DB(tokens, store_->delete_expired_access_tokens(now));
    ES_DB(throttle,
          store_->delete_stale_throttle(now - std::max(config_.fail_window_ms, config_.max_block_ms)));
    return {};
}

// --------------------------------------------------------------------------------------------- zatwierdzanie
AuthResult<std::vector<api::EnrollRequestInfo>> AuthService::list_pending() {
    const UnixMs now = now_();
    ES_DB(rows, store_->list_open_pending(now));
    std::vector<api::EnrollRequestInfo> out;
    out.reserve(rows->size());
    for (const infra::PendingRow& r : *rows) {
        ES_DB(owner, store_->find_user(r.request.user_id));
        if (*owner) {
            out.push_back(domain::to_dto(r.request, **owner, now));
        }
    }
    return out;
}

AuthResult<void> AuthService::decide(Id request_id, bool allow, std::string_view decided_by) {
    const UnixMs now = now_();
    ES_DB(row, store_->find_pending(request_id));
    if (!*row) {
        return std::unexpected(ErrorCode::not_found);
    }
    if (!domain::can_decide((*row)->request, now)) {
        return std::unexpected(ErrorCode::conflict);
    }
    auto tx = store_->db().begin();
    if (!tx) {
        return std::unexpected(ErrorCode::internal);
    }
    std::optional<Id> device_id;
    if (allow) {
        // Urządzenie bez tokenu: token powstaje przy pierwszym `poll` (wydawany raz).
        ES_DB(created,
              store_->create_device((*row)->request.user_id, (*row)->request.device_name, std::nullopt, now));
        device_id = *created;
    }
    ES_DB(decided, store_->decide_pending(request_id, allow, decided_by, device_id, now));
    if (!*decided) {
        return std::unexpected(ErrorCode::conflict);  // ~Transaction: ROLLBACK, urządzenie nie powstaje
    }
    if (!tx->commit()) {
        return std::unexpected(ErrorCode::internal);
    }
    return {};
}

AuthResult<void> AuthService::revoke_device(Id device_id) {
    ES_DB(found, store_->find_device(device_id));
    if (!*found) {
        return std::unexpected(ErrorCode::not_found);
    }
    ES_DB(done, store_->revoke_device(device_id, now_()));
    return {};
}

AuthResult<std::vector<domain::DeviceRecord>> AuthService::list_devices(Id user_id) {
    ES_DB(devices, store_->list_devices(user_id));
    return std::move(*devices);
}

AuthResult<void> AuthService::revoke_own_device(Id user_id, Id device_id) {
    ES_DB(found, store_->find_device(device_id));
    if (!found->has_value() || found->value().user_id != user_id) {
        return std::unexpected(ErrorCode::not_found);
    }
    ES_DB(done, store_->revoke_device(device_id, now_()));
    return {};
}

std::expected<std::vector<Id>, api::ApiError> AuthService::record_play_sessions(
    const Principal& who, const std::vector<api::PlaySession>& sessions) {
    constexpr UnixMs kMaxSessionMs = 7LL * 24 * 60 * 60 * 1000;
    constexpr UnixMs kClockSkewMs = 5LL * 60 * 1000;
    const UnixMs now = now_();
    for (std::size_t i = 0; i < sessions.size(); ++i) {
        const api::PlaySession& p = sessions[i];
        const std::string at = "/sessions/" + std::to_string(i) + "/ended_at";
        if (p.ended_at < p.started_at) {
            return std::unexpected(
                api::ApiError{ErrorCode::validation_failed, at, "koniec przed początkiem"});
        }
        if (p.ended_at - p.started_at > kMaxSessionMs) {
            return std::unexpected(
                api::ApiError{ErrorCode::validation_failed, at, "sesja dłuższa niż 7 dni"});
        }
        if (p.ended_at > now + kClockSkewMs) {
            return std::unexpected(api::ApiError{ErrorCode::validation_failed, at, "koniec w przyszłości"});
        }
    }
    auto accepted = store_->add_play_sessions(who.device.id, who.user.id, sessions);
    if (!accepted) {
        return std::unexpected(api::ApiError{ErrorCode::internal, "", "zapis sesji"});
    }
    return std::move(*accepted);
}

#undef ES_DB
#undef ES_OK

}  // namespace es::srv::app
