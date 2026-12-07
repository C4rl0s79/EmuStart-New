#include "es/srv/infra/gog_store.hpp"

#include "store_util.hpp"

namespace es::srv::infra {
namespace {

DbResult<std::int64_t> count(DbResult<Statement> s) {
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return *row ? s->column_int(0) : 0;
}

}  // namespace

DbResult<GogAccount> GogStore::account() {
    auto s =
        db_->prepare("SELECT state, gog_user_id, token_secret_ref, updated_at FROM gog_account WHERE id = 1");
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    GogAccount out;
    if (!*row) {
        return out;
    }
    // Stan spoza enumu (ręczna edycja bazy) = wymagane ponowne logowanie.
    out.state =
        api::parse<api::GogAccountState>(s->column_text(0)).value_or(api::GogAccountState::auth_required);
    if (!s->column_is_null(1)) {
        out.gog_user_id = s->column_text(1);
    }
    if (!s->column_is_null(2)) {
        out.token_secret_ref = s->column_text(2);
    }
    out.updated_at = detail::opt_int(*s, 3).value_or(0);
    return out;
}

DbResult<void> GogStore::put(const GogAccount& a) {
    auto s = db_->prepare(
        "INSERT INTO gog_account(id, state, gog_user_id, token_secret_ref, updated_at) VALUES(1, ?1, ?2, ?3, "
        "?4) "
        "ON CONFLICT(id) DO UPDATE SET state = excluded.state, gog_user_id = excluded.gog_user_id, "
        "token_secret_ref = excluded.token_secret_ref, updated_at = excluded.updated_at");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, api::to_string(a.state)));
    ES_TRY(a.gog_user_id ? s->bind_text(2, *a.gog_user_id) : s->bind_null(2));
    ES_TRY(a.token_secret_ref ? s->bind_text(3, *a.token_secret_ref) : s->bind_null(3));
    ES_TRY(s->bind_int(4, a.updated_at));
    return detail::run(s);
}

DbResult<std::int64_t> GogStore::products_owned() {
    return count(db_->prepare("SELECT COUNT(*) FROM gog_products WHERE owned = 1"));
}

DbResult<std::int64_t> GogStore::products_ingested() {
    return count(
        db_->prepare("SELECT COUNT(*) FROM gog_products WHERE owned = 1 AND current_build_id IS NOT NULL"));
}

}  // namespace es::srv::infra
