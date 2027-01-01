#include "es/srv/infra/account_store.hpp"

#include "store_util.hpp"

#include "es/srv/domain/library.hpp"

#include <cstring>
#include <span>
#include <utility>

namespace es::srv::infra {

namespace {

std::span<const std::byte> bytes_of(const Hash& h) noexcept {
    return std::as_bytes(std::span(h));
}

Hash hash_of(const std::vector<std::byte>& v) {
    Hash h{};
    if (v.size() == h.size()) {
        std::memcpy(h.data(), v.data(), h.size());
    }
    return h;
}

using detail::first_row;
using detail::opt_int;
using detail::run;

domain::User read_user(const Statement& s) {
    domain::User u;
    u.id = s.column_int(0);
    u.login = s.column_text(1);
    u.role = api::parse<api::UserRole>(s.column_text(2)).value_or(api::UserRole::user);
    u.created_at = opt_int(s, 3);
    u.disabled_at = opt_int(s, 4);
    return u;
}

domain::DeviceRecord read_device(const Statement& s) {
    domain::DeviceRecord d;
    d.id = s.column_int(0);
    d.user_id = s.column_int(1);
    d.name = s.column_text(2);
    d.state = api::parse<api::DeviceState>(s.column_text(3)).value_or(api::DeviceState::revoked);
    d.created_at = s.column_int(4);
    d.last_seen = opt_int(s, 5);
    d.revoked_at = opt_int(s, 6);
    return d;
}

PendingRow read_pending(const Statement& s) {
    PendingRow p;
    p.request.id = s.column_int(0);
    p.request.user_id = s.column_int(1);
    p.request.device_name = s.column_text(2);
    p.request.created_at = s.column_int(3);
    p.request.expires_at = s.column_int(4);
    p.request.decided_at = opt_int(s, 5);
    if (!s.column_is_null(6)) {
        p.request.allowed = s.column_int(6) != 0;
    }
    p.poll_hash = hash_of(s.column_blob(7));
    if (!s.column_is_null(8)) {
        p.device_id = s.column_int(8);
    }
    p.token_issued_at = opt_int(s, 9);
    return p;
}

constexpr std::string_view kZonePrivate = "private";
constexpr std::string_view kZonePublic = "public";

std::string_view zone_name(api::NetworkZone z) noexcept {
    return z == api::NetworkZone::public_ ? kZonePublic : kZonePrivate;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------- konta
DbResult<Id> AccountStore::create_user(std::string_view login, std::string_view pw_hash, api::UserRole role,
                                       UnixMs now) {
    // Numer konta nazywa folder zapisów u klienta, więc nie wraca po usunięciu konta ani po przywróceniu
    // starszej kopii bazy: poza pierwszym kontem jest nie mniejszy niż czas utworzenia w s.
    auto s = db_->prepare(
        "INSERT INTO users(id, login, pw_hash, role, created_at) "
        "SELECT CASE COUNT(*) WHEN 0 THEN 1 ELSE MAX(MAX(id) + 1, ?4 / 1000) END, ?1, ?2, ?3, ?4 FROM users");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, login));
    ES_TRY(s->bind_text(2, pw_hash));
    ES_TRY(s->bind_text(3, api::to_string(role)));
    ES_TRY(s->bind_int(4, now));
    ES_TRY(run(s));
    return db_->last_insert_rowid();
}

DbResult<std::optional<domain::User>> AccountStore::find_user(Id id) {
    auto s = db_->prepare("SELECT id, login, role, created_at, disabled_at FROM users WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<domain::User>(read_user(*s)) : std::nullopt;
}

DbResult<std::optional<std::pair<domain::User, std::string>>> AccountStore::find_user_by_login(
    std::string_view login) {
    auto s =
        db_->prepare("SELECT id, login, role, created_at, disabled_at, pw_hash FROM users WHERE login = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, login));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row) {
        return std::optional<std::pair<domain::User, std::string>>{};
    }
    return std::optional<std::pair<domain::User, std::string>>(std::pair(read_user(*s), s->column_text(5)));
}

DbResult<void> AccountStore::set_password(Id user_id, std::string_view pw_hash) {
    auto s = db_->prepare("UPDATE users SET pw_hash = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, pw_hash));
    return run(s);
}

DbResult<void> AccountStore::set_disabled(Id user_id, std::optional<UnixMs> disabled_at) {
    auto s = db_->prepare("UPDATE users SET disabled_at = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(disabled_at ? s->bind_int(2, *disabled_at) : s->bind_null(2));
    return run(s);
}

// ----------------------------------------------------------------------------------------------- urządzenia
DbResult<Id> AccountStore::create_device(Id user_id, std::string_view name,
                                         const std::optional<Hash>& token_hash, UnixMs now) {
    auto s = db_->prepare(
        "INSERT INTO devices(user_id, name, state, token_hash, created_at) VALUES(?1, ?2, 'active', ?3, ?4)");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, name));
    ES_TRY(token_hash ? s->bind_blob(3, bytes_of(*token_hash)) : s->bind_null(3));
    ES_TRY(s->bind_int(4, now));
    ES_TRY(run(s));
    return db_->last_insert_rowid();
}

DbResult<std::optional<domain::DeviceRecord>> AccountStore::find_device(Id id) {
    auto s = db_->prepare(
        "SELECT id, user_id, name, state, created_at, last_seen, revoked_at FROM devices WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<domain::DeviceRecord>(read_device(*s)) : std::nullopt;
}

DbResult<std::optional<domain::DeviceRecord>> AccountStore::find_device_by_token(const Hash& token_hash) {
    auto s = db_->prepare(
        "SELECT id, user_id, name, state, created_at, last_seen, revoked_at FROM devices WHERE token_hash = "
        "?1");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(token_hash)));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<domain::DeviceRecord>(read_device(*s)) : std::nullopt;
}

DbResult<std::vector<domain::DeviceRecord>> AccountStore::list_devices(Id user_id) {
    auto s = db_->prepare(
        "SELECT id, user_id, name, state, created_at, last_seen, revoked_at FROM devices WHERE user_id = ?1 "
        "ORDER BY id");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    std::vector<domain::DeviceRecord> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(read_device(*s));
    }
}

DbResult<void> AccountStore::set_device_token(Id device_id, const Hash& token_hash) {
    auto s = db_->prepare("UPDATE devices SET token_hash = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, device_id));
    ES_TRY(s->bind_blob(2, bytes_of(token_hash)));
    return run(s);
}

DbResult<void> AccountStore::touch_device(Id device_id, UnixMs now) {
    auto s = db_->prepare("UPDATE devices SET last_seen = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, device_id));
    ES_TRY(s->bind_int(2, now));
    return run(s);
}

DbResult<bool> AccountStore::revoke_device(Id device_id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE devices SET state = 'revoked', revoked_at = ?2 WHERE id = ?1 AND revoked_at IS NULL");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, device_id));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

// ------------------------------------------------------------------------------------------- tokeny dostępu
DbResult<void> AccountStore::insert_access_token(const Hash& token_hash, Id device_id, UnixMs expires_at) {
    auto s = db_->prepare("INSERT INTO access_tokens(token_hash, device_id, expires_at) VALUES(?1, ?2, ?3)");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(token_hash)));
    ES_TRY(s->bind_int(2, device_id));
    ES_TRY(s->bind_int(3, expires_at));
    return run(s);
}

DbResult<std::optional<AccessTokenRow>> AccountStore::find_access_token(const Hash& token_hash) {
    auto s = db_->prepare("SELECT device_id, expires_at FROM access_tokens WHERE token_hash = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(token_hash)));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<AccessTokenRow>(AccessTokenRow{s->column_int(0), s->column_int(1)})
                : std::nullopt;
}

DbResult<void> AccountStore::delete_access_token(const Hash& token_hash) {
    auto s = db_->prepare("DELETE FROM access_tokens WHERE token_hash = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(token_hash)));
    return run(s);
}

DbResult<int> AccountStore::delete_expired_access_tokens(UnixMs now) {
    auto s = db_->prepare("DELETE FROM access_tokens WHERE expires_at <= ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    ES_TRY(run(s));
    return db_->changes();
}

// ------------------------------------------------------------------------------------------ kody rejestracji
DbResult<Id> AccountStore::insert_enroll_code(const Hash& code_hash, Id user_id, std::string_view created_by,
                                              UnixMs now, UnixMs expires_at,
                                              const std::optional<std::string>& vault_transfer) {
    auto s = db_->prepare(
        "INSERT INTO enroll_codes(code_hash, user_id, created_by, created_at, expires_at, vault_transfer) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6)");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(code_hash)));
    ES_TRY(s->bind_int(2, user_id));
    ES_TRY(s->bind_text(3, created_by));
    ES_TRY(s->bind_int(4, now));
    ES_TRY(s->bind_int(5, expires_at));
    ES_TRY(vault_transfer ? s->bind_text(6, *vault_transfer) : s->bind_null(6));
    ES_TRY(run(s));
    return db_->last_insert_rowid();
}

DbResult<std::optional<EnrollCodeRow>> AccountStore::find_enroll_code(const Hash& code_hash) {
    auto s = db_->prepare(
        "SELECT id, user_id, expires_at, used_at, vault_transfer FROM enroll_codes WHERE code_hash = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, bytes_of(code_hash)));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row) {
        return std::optional<EnrollCodeRow>{};
    }
    return std::optional<EnrollCodeRow>(
        EnrollCodeRow{s->column_int(0), s->column_int(1), s->column_int(2), opt_int(*s, 3),
                      s->column_is_null(4) ? std::nullopt : std::optional<std::string>(s->column_text(4))});
}

DbResult<bool> AccountStore::use_enroll_code(Id code_id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE enroll_codes SET used_at = ?2, vault_transfer = NULL "
        "WHERE id = ?1 AND used_at IS NULL AND expires_at > ?2");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, code_id));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

// ---------------------------------------------------------------------------------------- zgłoszenia
// rejestracji
DbResult<Id> AccountStore::insert_pending(Id user_id, std::string_view device_name, const Hash& poll_hash,
                                          std::string_view peer_addr, api::NetworkZone zone, UnixMs now,
                                          UnixMs expires_at) {
    auto s = db_->prepare(
        "INSERT INTO enroll_pending(user_id, device_name, poll_hash, peer_addr, zone, created_at, "
        "expires_at) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, device_name));
    ES_TRY(s->bind_blob(3, bytes_of(poll_hash)));
    ES_TRY(s->bind_text(4, peer_addr));
    ES_TRY(s->bind_text(5, zone_name(zone)));
    ES_TRY(s->bind_int(6, now));
    ES_TRY(s->bind_int(7, expires_at));
    ES_TRY(run(s));
    return db_->last_insert_rowid();
}

DbResult<std::optional<PendingRow>> AccountStore::find_pending(Id id) {
    auto s = db_->prepare(
        "SELECT id, user_id, device_name, created_at, expires_at, decided_at, allowed, poll_hash, device_id, "
        "token_issued_at FROM enroll_pending WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<PendingRow>(read_pending(*s)) : std::nullopt;
}

DbResult<std::vector<PendingRow>> AccountStore::list_open_pending(UnixMs now) {
    auto s = db_->prepare(
        "SELECT id, user_id, device_name, created_at, expires_at, decided_at, allowed, poll_hash, device_id, "
        "token_issued_at FROM enroll_pending WHERE decided_at IS NULL AND expires_at > ?1 ORDER BY id");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    std::vector<PendingRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(read_pending(*s));
    }
}

DbResult<std::int64_t> AccountStore::count_open_pending(std::optional<Id> user_id, UnixMs now) {
    auto s = db_->prepare(
        "SELECT COUNT(*) FROM enroll_pending WHERE decided_at IS NULL AND expires_at > ?1 "
        "AND (?2 IS NULL OR user_id = ?2)");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    ES_TRY(user_id ? s->bind_int(2, *user_id) : s->bind_null(2));
    auto row = first_row(s);
    ES_TRY(row);
    return s->column_int(0);
}

DbResult<bool> AccountStore::decide_pending(Id id, bool allow, std::string_view decided_by,
                                            std::optional<Id> device_id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE enroll_pending SET decided_at = ?2, decided_by = ?3, allowed = ?4, device_id = ?5 "
        "WHERE id = ?1 AND decided_at IS NULL AND expires_at > ?2");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(s->bind_text(3, decided_by));
    ES_TRY(s->bind_int(4, allow ? 1 : 0));
    ES_TRY(device_id ? s->bind_int(5, *device_id) : s->bind_null(5));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

DbResult<bool> AccountStore::mark_token_issued(Id id, UnixMs now) {
    auto s = db_->prepare(
        "UPDATE enroll_pending SET token_issued_at = ?2 WHERE id = ?1 AND allowed = 1 AND token_issued_at IS "
        "NULL");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    ES_TRY(s->bind_int(2, now));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

// --------------------------------------------------------------------------------------------- limity prób
DbResult<ThrottleRow> AccountStore::throttle(api::NetworkZone zone, std::string_view addr,
                                             std::string_view login) {
    auto s = db_->prepare(
        "SELECT fails, window_start, blocked_until, block_level FROM auth_throttle "
        "WHERE zone = ?1 AND addr = ?2 AND login = ?3");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, zone_name(zone)));
    ES_TRY(s->bind_text(2, addr));
    ES_TRY(s->bind_text(3, login));
    auto row = first_row(s);
    ES_TRY(row);
    if (!*row) {
        return ThrottleRow{};
    }
    return ThrottleRow{s->column_int(0), s->column_int(1), s->column_int(2), s->column_int(3)};
}

DbResult<void> AccountStore::put_throttle(api::NetworkZone zone, std::string_view addr,
                                          std::string_view login, const ThrottleRow& row) {
    auto s = db_->prepare(
        "INSERT INTO auth_throttle(zone, addr, login, fails, window_start, blocked_until, block_level) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7) ON CONFLICT(zone, addr, login) DO UPDATE SET fails = "
        "excluded.fails, "
        "window_start = excluded.window_start, blocked_until = excluded.blocked_until, "
        "block_level = excluded.block_level");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, zone_name(zone)));
    ES_TRY(s->bind_text(2, addr));
    ES_TRY(s->bind_text(3, login));
    ES_TRY(s->bind_int(4, row.fails));
    ES_TRY(s->bind_int(5, row.window_start));
    ES_TRY(s->bind_int(6, row.blocked_until));
    ES_TRY(s->bind_int(7, row.block_level));
    return run(s);
}

DbResult<int> AccountStore::delete_stale_throttle(UnixMs cutoff) {
    auto s = db_->prepare("DELETE FROM auth_throttle WHERE blocked_until <= ?1 AND window_start <= ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, cutoff));
    ES_TRY(run(s));
    return db_->changes();
}

DbResult<void> AccountStore::clear_throttle(api::NetworkZone zone, std::string_view addr,
                                            std::string_view login) {
    auto s = db_->prepare("DELETE FROM auth_throttle WHERE zone = ?1 AND addr = ?2 AND login = ?3");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, zone_name(zone)));
    ES_TRY(s->bind_text(2, addr));
    ES_TRY(s->bind_text(3, login));
    return run(s);
}

// ---------------------------------------------------------------------------------------- panel lokalny

namespace {

AdminUserRow read_admin_user(const Statement& s) {
    AdminUserRow r;
    r.user = read_user(s);
    if (!s.column_is_null(5)) {
        r.steam_id64 = s.column_text(5);
    }
    r.devices = static_cast<int>(s.column_int(6));
    return r;
}

}  // namespace

DbResult<std::vector<AdminUserRow>> AccountStore::admin_users(std::size_t limit) {
    auto s = db_->prepare(
        "SELECT u.id, u.login, u.role, u.created_at, u.disabled_at, u.steam_id64, "
        "(SELECT COUNT(*) FROM devices d WHERE d.user_id = u.id AND d.state != 'revoked') "
        "FROM users u ORDER BY u.login LIMIT ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, static_cast<std::int64_t>(limit)));
    std::vector<AdminUserRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(read_admin_user(*s));
    }
}

DbResult<std::optional<AdminUserRow>> AccountStore::admin_user(Id id) {
    auto s = db_->prepare(
        "SELECT u.id, u.login, u.role, u.created_at, u.disabled_at, u.steam_id64, "
        "(SELECT COUNT(*) FROM devices d WHERE d.user_id = u.id AND d.state != 'revoked') "
        "FROM users u WHERE u.id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<AdminUserRow>(read_admin_user(*s)) : std::nullopt;
}

DbResult<void> AccountStore::set_role(Id user_id, api::UserRole role) {
    auto s = db_->prepare("UPDATE users SET role = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, api::to_string(role)));
    return run(s);
}

DbResult<void> AccountStore::set_steam_id(Id user_id, const std::optional<std::string>& steam_id64) {
    auto s = db_->prepare("UPDATE users SET steam_id64 = ?2 WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(steam_id64 ? s->bind_text(2, *steam_id64) : s->bind_null(2));
    return run(s);
}

DbResult<bool> AccountStore::delete_user(Id user_id) {
    auto s = db_->prepare("DELETE FROM users WHERE id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

DbResult<std::int64_t> AccountStore::count_active_admins() {
    auto s = db_->prepare("SELECT COUNT(*) FROM users WHERE role = 'admin' AND disabled_at IS NULL");
    ES_TRY(s);
    auto row = first_row(s);
    ES_TRY(row);
    return s->column_int(0);
}

DbResult<std::vector<EnrollCodeInfoRow>> AccountStore::active_enroll_codes(UnixMs now) {
    auto s = db_->prepare(
        "SELECT id, user_id, created_at, expires_at, used_at FROM enroll_codes "
        "WHERE used_at IS NULL AND expires_at > ?1 ORDER BY id LIMIT 256");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    std::vector<EnrollCodeInfoRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(EnrollCodeInfoRow{s->column_int(0), s->column_int(1), s->column_int(2),
                                        s->column_int(3), opt_int(*s, 4)});
    }
}

DbResult<bool> AccountStore::revoke_enroll_code(Id code_id) {
    auto s = db_->prepare("DELETE FROM enroll_codes WHERE id = ?1 AND used_at IS NULL");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, code_id));
    ES_TRY(run(s));
    return db_->changes() == 1;
}

DbResult<int> AccountStore::revoke_user_enroll_codes(Id user_id, std::string_view created_by) {
    auto s =
        db_->prepare("DELETE FROM enroll_codes WHERE user_id = ?1 AND created_by = ?2 AND used_at IS NULL");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, created_by));
    ES_TRY(run(s));
    return db_->changes();
}

DbResult<std::vector<AdminDeviceRow>> AccountStore::admin_devices(std::optional<Id> user_id,
                                                                  std::optional<api::DeviceState> state,
                                                                  std::size_t limit) {
    auto s = db_->prepare(
        "SELECT d.id, d.user_id, d.name, d.state, d.created_at, d.last_seen, d.revoked_at, u.login "
        "FROM devices d JOIN users u ON u.id = d.user_id "
        "WHERE (?1 IS NULL OR d.user_id = ?1) AND (?2 IS NULL OR d.state = ?2) ORDER BY d.id LIMIT ?3");
    ES_TRY(s);
    ES_TRY(user_id ? s->bind_int(1, *user_id) : s->bind_null(1));
    ES_TRY(state ? s->bind_text(2, api::to_string(*state)) : s->bind_null(2));
    ES_TRY(s->bind_int(3, static_cast<std::int64_t>(limit)));
    std::vector<AdminDeviceRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(AdminDeviceRow{read_device(*s), s->column_text(7)});
    }
}

DbResult<std::vector<std::int64_t>> AccountStore::add_play_sessions(
    Id device_id, Id user_id, const std::vector<api::PlaySession>& sessions) {
    auto tx = db_->begin();
    ES_TRY(tx);
    std::vector<std::int64_t> accepted;
    accepted.reserve(sessions.size());
    for (const api::PlaySession& p : sessions) {
        // Klucz gry → numer wewnętrzny (5c-29). Nieznana gra: sesja przyjęta bez zapisu (klient ją usuwa).
        const auto key = domain::split_game_key(p.game_id);
        auto find = db_->prepare(
            "SELECT e.game_id FROM game_ext_ids e JOIN games g ON g.id = e.game_id AND g.source = e.source "
            "WHERE e.source = ?1 AND e.ext_id = ?2");
        ES_TRY(find);
        ES_TRY(find->bind_text(1, key ? api::to_string(key->source) : std::string_view{}));
        ES_TRY(find->bind_text(2, key ? std::string_view(key->ext_id) : std::string_view{}));
        auto found = find->step();
        ES_TRY(found);
        if (!*found) {
            accepted.push_back(p.client_session_id);
            continue;
        }
        const std::int64_t game_id = find->column_int(0);
        auto ins = db_->prepare(
            "INSERT INTO play_sessions(device_id, client_session_id, user_id, game_id, started_at, ended_at) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(device_id, client_session_id) DO NOTHING");
        ES_TRY(ins);
        ES_TRY(ins->bind_int(1, device_id));
        ES_TRY(ins->bind_int(2, p.client_session_id));
        ES_TRY(ins->bind_int(3, user_id));
        ES_TRY(ins->bind_int(4, game_id));
        ES_TRY(ins->bind_int(5, p.started_at));
        ES_TRY(ins->bind_int(6, p.ended_at));
        ES_TRY(run(ins));
        if (db_->changes() == 1) {
            auto stats = db_->prepare(
                "INSERT INTO user_game_stats(user_id, game_id, playtime_s, last_played) VALUES(?1, ?2, ?3, "
                "?4) "
                "ON CONFLICT(user_id, game_id) DO UPDATE SET playtime_s = coalesce(playtime_s, 0) + "
                "excluded.playtime_s, last_played = max(coalesce(last_played, 0), excluded.last_played)");
            ES_TRY(stats);
            ES_TRY(stats->bind_int(1, user_id));
            ES_TRY(stats->bind_int(2, game_id));
            ES_TRY(stats->bind_int(3, (p.ended_at - p.started_at) / 1000));
            ES_TRY(stats->bind_int(4, p.ended_at));
            ES_TRY(run(stats));
        }
        accepted.push_back(p.client_session_id);
    }
    ES_TRY(tx->commit());
    return accepted;
}

#undef ES_TRY

}  // namespace es::srv::infra
