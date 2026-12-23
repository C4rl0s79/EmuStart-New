#include "es/srv/infra/web_store.hpp"

#include "store_util.hpp"

#include <cstring>
#include <span>

namespace es::srv::infra {

using detail::first_row;
using detail::opt_int;
using detail::run;
using domain::Id;
using domain::UnixMs;

namespace {

WebInvite read_invite(const Statement& s) {
    WebInvite i;
    i.id = s.column_int(0);
    i.email = s.column_text(1);
    i.user_id = opt_int(s, 2);
    const auto hash = s.column_blob(3);
    if (hash.size() == i.token_hash.size()) {
        std::memcpy(i.token_hash.data(), hash.data(), hash.size());
    }
    i.created_at = s.column_int(4);
    i.expires_at = s.column_int(5);
    return i;
}

DbResult<std::optional<WebInvite>> one_invite(DbResult<Statement>& s) {
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<WebInvite>(read_invite(*s)) : std::nullopt;
}

}  // namespace

DbResult<std::optional<GoogleLink>> WebStore::find_link(std::string_view sub) {
    auto s = db_->prepare("SELECT user_id, sub, email FROM google_links WHERE sub = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, sub));
    auto row = first_row(s);
    ES_TRY(row);
    return *row ? std::optional<GoogleLink>({s->column_int(0), s->column_text(1), s->column_text(2)})
                : std::nullopt;
}

DbResult<std::vector<GoogleLink>> WebStore::links() {
    auto s = db_->prepare("SELECT user_id, sub, email FROM google_links ORDER BY email");
    ES_TRY(s);
    std::vector<GoogleLink> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back({s->column_int(0), s->column_text(1), s->column_text(2)});
    }
}

DbResult<void> WebStore::link(Id user_id, std::string_view sub, std::string_view email, UnixMs now) {
    auto del = db_->prepare("DELETE FROM google_links WHERE sub = ?1 OR user_id = ?2");
    ES_TRY(del);
    ES_TRY(del->bind_text(1, sub));
    ES_TRY(del->bind_int(2, user_id));
    ES_TRY(run(del));
    auto s = db_->prepare("INSERT INTO google_links(user_id, sub, email, linked_at) VALUES(?1, ?2, ?3, ?4)");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    ES_TRY(s->bind_text(2, sub));
    ES_TRY(s->bind_text(3, email));
    ES_TRY(s->bind_int(4, now));
    return run(s);
}

DbResult<bool> WebStore::unlink(Id user_id) {
    auto s = db_->prepare("DELETE FROM google_links WHERE user_id = ?1 RETURNING user_id");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, user_id));
    return first_row(s);
}

DbResult<Id> WebStore::put_invite(const WebInvite& i) {
    auto s = db_->prepare(
        "INSERT INTO web_invites(email, user_id, token_hash, created_at, expires_at) VALUES(?1, ?2, ?3, ?4, "
        "?5) "
        "ON CONFLICT(email) DO UPDATE SET user_id = excluded.user_id, token_hash = excluded.token_hash, "
        "created_at = excluded.created_at, expires_at = excluded.expires_at RETURNING id");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, i.email));
    ES_TRY(i.user_id ? s->bind_int(2, *i.user_id) : s->bind_null(2));
    ES_TRY(s->bind_blob(3, std::as_bytes(std::span(i.token_hash))));
    ES_TRY(s->bind_int(4, i.created_at));
    ES_TRY(s->bind_int(5, i.expires_at));
    auto row = first_row(s);
    ES_TRY(row);
    const Id id = s->column_int(0);
    ES_TRY(run(s));
    return id;
}

DbResult<std::vector<WebInvite>> WebStore::invites() {
    auto s = db_->prepare(
        "SELECT id, email, user_id, token_hash, created_at, expires_at FROM web_invites ORDER BY created_at");
    ES_TRY(s);
    std::vector<WebInvite> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(read_invite(*s));
    }
}

DbResult<std::optional<WebInvite>> WebStore::find_invite(std::string_view email, UnixMs now) {
    auto s = db_->prepare(
        "SELECT id, email, user_id, token_hash, created_at, expires_at FROM web_invites "
        "WHERE email = ?1 AND expires_at > ?2");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, email));
    ES_TRY(s->bind_int(2, now));
    return one_invite(s);
}

DbResult<std::optional<WebInvite>> WebStore::find_invite(const crypto::Sha256Digest& token_hash, UnixMs now) {
    auto s = db_->prepare(
        "SELECT id, email, user_id, token_hash, created_at, expires_at FROM web_invites "
        "WHERE token_hash = ?1 AND expires_at > ?2");
    ES_TRY(s);
    ES_TRY(s->bind_blob(1, std::as_bytes(std::span(token_hash))));
    ES_TRY(s->bind_int(2, now));
    return one_invite(s);
}

DbResult<bool> WebStore::delete_invite(Id id) {
    auto s = db_->prepare("DELETE FROM web_invites WHERE id = ?1 RETURNING id");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, id));
    return first_row(s);
}

}  // namespace es::srv::infra
