#include "es/srv/infra/gog_store.hpp"

#include "store_util.hpp"

#include <cstddef>

namespace es::srv::infra {
namespace {

using detail::opt_int;
using detail::run;

DbResult<std::int64_t> count(DbResult<Statement> s) {
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return *row ? s->column_int(0) : 0;
}

DbResult<std::optional<std::int64_t>> single(DbResult<Statement> s) {
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return *row ? opt_int(*s, 0) : std::nullopt;
}

DbResult<std::vector<std::string>> ids(DbResult<Statement>& s) {
    ES_TRY(s);
    std::vector<std::string> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.push_back(s->column_text(0));
    }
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

DbResult<void> GogStore::set_owned(std::span<const std::string> product_ids) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto clear = db_->prepare("UPDATE gog_products SET owned = 0 WHERE owned IS NOT 0");
    ES_TRY(run(clear));
    auto s = db_->prepare(
        "INSERT INTO gog_products(product_id, owned) VALUES(?1, 1) "
        "ON CONFLICT(product_id) DO UPDATE SET owned = 1");
    ES_TRY(s);
    for (const std::string& id : product_ids) {
        ES_TRY(s->reset());
        ES_TRY(s->bind_text(1, id));
        ES_TRY(run(s));
    }
    return tx->commit();
}

DbResult<std::vector<std::string>> GogStore::pending_meta(std::size_t limit) {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind IS NULL ORDER BY product_id LIMIT ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, static_cast<std::int64_t>(limit)));
    return ids(s);
}

DbResult<void> GogStore::set_meta(std::string_view product_id, std::string_view kind,
                                  const std::optional<std::string>& title,
                                  std::span<const std::string> dlc_ids) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare("UPDATE gog_products SET kind = ?2, title = ?3 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, kind));
    ES_TRY(title ? s->bind_text(3, *title) : s->bind_null(3));
    ES_TRY(run(s));
    auto dlc = db_->prepare("UPDATE gog_products SET base_product_id = ?1 WHERE product_id = ?2");
    ES_TRY(dlc);
    for (const std::string& id : dlc_ids) {
        ES_TRY(dlc->reset());
        ES_TRY(dlc->bind_text(1, product_id));
        ES_TRY(dlc->bind_text(2, id));
        ES_TRY(run(dlc));
    }
    return tx->commit();
}

DbResult<std::optional<GogProduct>> GogStore::product(std::string_view product_id) {
    auto s = db_->prepare(
        "SELECT coalesce(kind, ''), coalesce(owned, 0), current_build_id FROM gog_products WHERE product_id "
        "= ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    auto row = s->step();
    ES_TRY(row);
    if (!*row) {
        return std::optional<GogProduct>{};
    }
    GogProduct p{std::string(product_id), s->column_text(0), s->column_int(1) == 1, std::nullopt};
    if (!s->column_is_null(2)) {
        p.current_build_id = s->column_text(2);
    }
    return std::optional<GogProduct>{std::move(p)};
}

DbResult<std::vector<std::pair<std::string, std::optional<std::int64_t>>>> GogStore::slots() {
    auto s = db_->prepare("SELECT product_id, check_slot FROM gog_products");
    ES_TRY(s);
    std::vector<std::pair<std::string, std::optional<std::int64_t>>> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        out.emplace_back(s->column_text(0), opt_int(*s, 1));
    }
}

DbResult<void> GogStore::set_slot(std::string_view product_id, std::int64_t slot,
                                  std::int64_t next_check_at) {
    auto s =
        db_->prepare("UPDATE gog_products SET check_slot = ?2, next_check_at = ?3 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_int(2, slot));
    ES_TRY(s->bind_int(3, next_check_at));
    return run(s);
}

DbResult<std::vector<std::string>> GogStore::due_games(std::int64_t now, std::size_t limit) {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind = 'game' AND next_check_at <= ?1 "
        "ORDER BY next_check_at LIMIT ?2");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now));
    ES_TRY(s->bind_int(2, static_cast<std::int64_t>(limit)));
    return ids(s);
}

DbResult<void> GogStore::set_next_check(std::string_view product_id, std::int64_t at) {
    auto s = db_->prepare("UPDATE gog_products SET next_check_at = ?2 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_int(2, at));
    return run(s);
}

DbResult<std::optional<std::string>> GogStore::new_build(std::string_view product_id) {
    auto s = db_->prepare(
        "SELECT build_id FROM gog_builds_seen WHERE product_id = ?1 AND os = 'windows' AND state = 'new' "
        "ORDER BY date_published DESC LIMIT 1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    auto out = ids(s);
    ES_TRY(out);
    return out->empty() ? std::nullopt : std::optional(out->front());
}

DbResult<void> GogStore::finish_ingest(std::string_view product_id, std::string_view build_id) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto p = db_->prepare(
        "UPDATE gog_products SET current_build_id = ?2, last_error = NULL WHERE product_id = ?1");
    ES_TRY(p);
    ES_TRY(p->bind_text(1, product_id));
    ES_TRY(p->bind_text(2, build_id));
    ES_TRY(run(p));
    auto b = db_->prepare(
        "UPDATE gog_builds_seen SET state = 'ingested' WHERE product_id = ?1 AND os = 'windows' AND build_id "
        "= ?2");
    ES_TRY(b);
    ES_TRY(b->bind_text(1, product_id));
    ES_TRY(b->bind_text(2, build_id));
    ES_TRY(run(b));
    return tx->commit();
}

DbResult<void> GogStore::set_error(std::string_view product_id, std::string_view error) {
    auto s = db_->prepare("UPDATE gog_products SET last_error = ?2 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, error));
    return run(s);
}

DbResult<std::vector<std::string>> GogStore::owned_dlcs(std::string_view base_product_id) {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind = 'dlc' AND base_product_id = ?1 "
        "ORDER BY product_id");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, base_product_id));
    return ids(s);
}

DbResult<std::vector<std::string>> GogStore::owned_games() {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind = 'game' ORDER BY product_id");
    return ids(s);
}

DbResult<void> GogStore::record_check(std::string_view product_id, std::span<const GogBuild> builds,
                                      const GogBuild* picked, std::int64_t now,
                                      const std::optional<std::string>& error) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto b = db_->prepare(
        "INSERT INTO gog_builds_seen(product_id, os, build_id, generation, date_published, branch) "
        "VALUES(?1, 'windows', ?2, ?3, ?4, ?5) ON CONFLICT(product_id, os, build_id) DO UPDATE SET "
        "generation = excluded.generation, date_published = excluded.date_published, branch = "
        "excluded.branch");
    ES_TRY(b);
    for (const GogBuild& g : builds) {
        ES_TRY(b->reset());
        ES_TRY(b->bind_text(1, product_id));
        ES_TRY(b->bind_text(2, g.build_id));
        ES_TRY(b->bind_int(3, g.generation));
        ES_TRY(g.date_published ? b->bind_int(4, *g.date_published) : b->bind_null(4));
        ES_TRY(g.branch ? b->bind_text(5, *g.branch) : b->bind_null(5));
        ES_TRY(run(b));
    }
    if (picked != nullptr) {
        auto n = db_->prepare(
            "UPDATE gog_builds_seen SET state = 'new' WHERE product_id = ?1 AND os = 'windows' AND build_id "
            "= ?2 "
            "AND state IS NULL AND ?2 IS NOT (SELECT current_build_id FROM gog_products WHERE product_id = "
            "?1)");
        ES_TRY(n);
        ES_TRY(n->bind_text(1, product_id));
        ES_TRY(n->bind_text(2, picked->build_id));
        ES_TRY(run(n));
    }
    auto p = db_->prepare(
        "UPDATE gog_products SET generation = coalesce(?2, generation), last_checked_at = ?3, last_error = "
        "?4 "
        "WHERE product_id = ?1");
    ES_TRY(p);
    ES_TRY(p->bind_text(1, product_id));
    ES_TRY(picked != nullptr ? p->bind_int(2, picked->generation) : p->bind_null(2));
    ES_TRY(p->bind_int(3, now));
    ES_TRY(error ? p->bind_text(4, *error) : p->bind_null(4));
    ES_TRY(run(p));
    return tx->commit();
}

DbResult<std::optional<std::int64_t>> GogStore::last_library_refresh() {
    return single(db_->prepare(
        "SELECT MAX(updated_at) FROM jobs WHERE kind = 'gog_library_refresh' AND state = 'completed'"));
}

DbResult<std::optional<std::int64_t>> GogStore::next_check() {
    return single(
        db_->prepare("SELECT MIN(next_check_at) FROM gog_products WHERE owned = 1 AND kind = 'game'"));
}

}  // namespace es::srv::infra
