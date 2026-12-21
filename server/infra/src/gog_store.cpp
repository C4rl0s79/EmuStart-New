#include "es/srv/infra/gog_store.hpp"

#include "store_util.hpp"

#include <algorithm>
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

DbResult<std::pair<std::int64_t, std::int64_t>> GogStore::meta_progress() {
    auto s =
        db_->prepare("SELECT coalesce(sum(kind IS NOT NULL), 0), count(*) FROM gog_products WHERE owned = 1");
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return std::pair{s->column_int(0), s->column_int(1)};
}

DbResult<void> GogStore::set_meta(std::string_view product_id, std::string_view kind,
                                  const std::optional<std::string>& title,
                                  std::span<const std::string> dlc_ids,
                                  const std::optional<std::string>& slug) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare("UPDATE gog_products SET kind = ?2, title = ?3, slug = ?4 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, kind));
    ES_TRY(title ? s->bind_text(3, *title) : s->bind_null(3));
    ES_TRY(slug ? s->bind_text(4, *slug) : s->bind_null(4));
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
        "SELECT coalesce(kind, ''), coalesce(owned, 0), current_build_id, title, slug, download_choice "
        "FROM gog_products "
        "WHERE "
        "product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    auto row = s->step();
    ES_TRY(row);
    if (!*row) {
        return std::optional<GogProduct>{};
    }
    GogProduct p{std::string(product_id),
                 s->column_text(0),
                 s->column_int(1) == 1,
                 std::nullopt,
                 std::nullopt,
                 std::nullopt};
    if (!s->column_is_null(2)) {
        p.current_build_id = s->column_text(2);
    }
    if (!s->column_is_null(3)) {
        p.title = s->column_text(3);
    }
    if (!s->column_is_null(4)) {
        p.slug = s->column_text(4);
    }
    if (!s->column_is_null(5)) {
        p.download_choice = s->column_text(5);
    }
    return std::optional<GogProduct>{std::move(p)};
}

DbResult<std::optional<std::string>> GogStore::extras_folder() {
    auto s = db_->prepare("SELECT path FROM gog_extras_folder WHERE id = 1");
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return *row ? std::optional<std::string>{s->column_text(0)} : std::optional<std::string>{};
}

DbResult<std::vector<GogGameRow>> GogStore::games(std::size_t limit) {
    // job: 2 = trwa (running/paused/retry_wait), 1 = w kolejce, NULL = brak zadania `gog_ingest`.
    auto s = db_->prepare(
        "SELECT p.product_id, COALESCE(p.title, ''), p.current_build_id, p.last_error, "
        "COALESCE((SELECT SUM(m.size) FROM packages pk JOIN version_units vu ON vu.version_id = "
        "pk.current_version_id "
        " JOIN manifests m ON m.sha256 = vu.manifest_sha256 WHERE pk.id = 'gog:' || p.product_id), "
        "p.plan_total_bytes), "
        "(SELECT MAX(CASE j.state WHEN 'queued' THEN 1 ELSE 2 END) FROM jobs j WHERE j.kind = 'gog_ingest' "
        " AND j.target = p.product_id AND j.state IN ('queued', 'running', 'paused', 'retry_wait')), "
        "EXISTS(SELECT 1 FROM gog_builds_seen b WHERE b.product_id = p.product_id AND b.state = 'new'), "
        "p.download_choice IS 'never', "
        "(SELECT b.build_id FROM gog_builds_seen b WHERE b.product_id = p.product_id AND b.os = 'windows' "
        " ORDER BY b.date_published DESC LIMIT 1), "
        "p.plan_download_bytes, p.plan_reused_bytes "
        "FROM gog_products p WHERE p.owned = 1 AND p.kind = 'game' "
        "ORDER BY COALESCE(p.title, p.product_id) COLLATE NOCASE, p.product_id LIMIT ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, static_cast<std::int64_t>(limit)));
    std::vector<GogGameRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            break;
        }
        GogGameRow g;
        g.product_id = s->column_text(0);
        g.title = s->column_text(1);
        const bool has_current = !s->column_is_null(2);
        if (has_current) {
            g.build_id = s->column_text(2);
        } else if (!s->column_is_null(8)) {
            g.build_id = s->column_text(8);
        }
        std::optional<std::string> error;
        if (!s->column_is_null(3) && !s->column_text(3).empty()) {
            error = s->column_text(3);
        }
        if (!s->column_is_null(4)) {
            g.size = s->column_int(4);
        }
        if (!s->column_is_null(9)) {
            g.download_bytes = s->column_int(9);
        }
        if (!s->column_is_null(10)) {
            g.reused_bytes = s->column_int(10);
        }
        const std::int64_t job = s->column_is_null(5) ? 0 : s->column_int(5);
        const bool fresh_build = s->column_int(6) != 0;
        using St = api::GogGameState;
        if (job == 2) {
            g.state = St::ingesting;
        } else if (job == 1) {
            g.state = St::queued;
        } else if (error) {
            g.state = St::failed;
            g.error = std::move(error);
        } else if (s->column_int(7) != 0 && !has_current) {
            g.state = St::excluded;
        } else if (fresh_build) {
            g.state = St::update_available;
        } else {
            g.state = has_current ? St::ingested : St::not_ingested;
        }
        out.push_back(std::move(g));
    }
    return out;
}

DbResult<std::optional<GogStore::MediaRef>> GogStore::media_ref(std::string_view product_id,
                                                                api::MediaKind kind) {
    auto s = db_->prepare(
        "SELECT g.url, g.media_id, m.sha256 FROM gog_media g JOIN media m ON m.id = g.media_id "
        "WHERE g.product_id = ?1 AND g.kind = ?2");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, api::to_string(kind)));
    auto row = s->step();
    ES_TRY(row);
    if (!*row) {
        return std::optional<MediaRef>{};
    }
    return std::optional<MediaRef>{MediaRef{s->column_text(0), s->column_int(1), s->column_blob(2)}};
}

DbResult<void> GogStore::set_media_url(std::string_view product_id, api::MediaKind kind, std::string_view url,
                                       std::int64_t media_id) {
    auto s = db_->prepare(
        "INSERT INTO gog_media(product_id, kind, url, media_id) VALUES(?1, ?2, ?3, ?4) "
        "ON CONFLICT(product_id, kind) DO UPDATE SET url = excluded.url, media_id = excluded.media_id");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, api::to_string(kind)));
    ES_TRY(s->bind_text(3, url));
    ES_TRY(s->bind_int(4, media_id));
    auto row = s->step();
    ES_TRY(row);
    return {};
}

DbResult<bool> GogStore::has_logo(std::string_view product_id) {
    auto s = db_->prepare("SELECT 1 FROM gog_media WHERE product_id = ?1 AND kind = 'logo' LIMIT 1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    auto row = s->step();
    ES_TRY(row);
    return *row;
}

DbResult<void> GogStore::set_extras_folder(const std::optional<std::string>& path, std::int64_t now) {
    auto s = path
                 ? db_->prepare(
                       "INSERT INTO gog_extras_folder(id, path, set_at) VALUES(1, ?1, ?2) ON CONFLICT(id) DO "
                       "UPDATE SET path = excluded.path, set_at = excluded.set_at")
                 : db_->prepare("DELETE FROM gog_extras_folder WHERE id = 1");
    ES_TRY(s);
    if (path) {
        ES_TRY(s->bind_text(1, *path));
        ES_TRY(s->bind_int(2, now));
    }
    return run(s);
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

DbResult<std::vector<GogProduct>> GogStore::waiting_new() {
    auto s = db_->prepare(
        "SELECT p.product_id, p.current_build_id, p.download_choice FROM gog_products p "
        "WHERE p.owned = 1 AND p.kind = 'game' AND EXISTS (SELECT 1 FROM gog_builds_seen b "
        "WHERE b.product_id = p.product_id AND b.os = 'windows' AND b.state = 'new') "
        "ORDER BY COALESCE(p.title, p.product_id) COLLATE NOCASE, p.product_id");
    ES_TRY(s);
    std::vector<GogProduct> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        GogProduct p;
        p.product_id = s->column_text(0);
        if (!s->column_is_null(1)) {
            p.current_build_id = s->column_text(1);
        }
        if (!s->column_is_null(2)) {
            p.download_choice = s->column_text(2);
        }
        out.push_back(std::move(p));
    }
}

DbResult<void> GogStore::set_choice(std::string_view product_id, std::optional<std::string_view> choice) {
    auto s = db_->prepare("UPDATE gog_products SET download_choice = ?2 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(choice ? s->bind_text(2, *choice) : s->bind_null(2));
    return run(s);
}

DbResult<void> GogStore::forget_ingest(std::string_view product_id) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto b =
        db_->prepare("UPDATE gog_builds_seen SET state = NULL WHERE product_id = ?1 AND state = 'ingested'");
    ES_TRY(b);
    ES_TRY(b->bind_text(1, product_id));
    ES_TRY(run(b));
    auto p = db_->prepare("UPDATE gog_products SET current_build_id = NULL WHERE product_id = ?1");
    ES_TRY(p);
    ES_TRY(p->bind_text(1, product_id));
    ES_TRY(run(p));
    return tx->commit();
}

DbResult<bool> GogStore::reingest(std::string_view product_id) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto s = db_->prepare(
        "UPDATE gog_builds_seen SET state = 'new' WHERE product_id = ?1 AND os = 'windows' AND build_id = "
        "(SELECT current_build_id FROM gog_products WHERE product_id = ?1)");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(run(s));
    const bool changed = db_->changes() > 0;
    if (changed) {
        // Audyt 5d: plan po pobraniu (0 do pobrania, `finish_ingest`) przestaje być prawdą — nieznany do
        // następnego sprawdzenia; inaczej Aktualizacje pokazują naprawianą grę jako „na dysku (0 B)”.
        auto p = db_->prepare(
            "UPDATE gog_products SET plan_download_bytes = NULL, plan_reused_bytes = NULL WHERE product_id = "
            "?1");
        ES_TRY(p);
        ES_TRY(p->bind_text(1, product_id));
        ES_TRY(run(p));
    }
    ES_TRY(tx->commit());
    return changed;
}

DbResult<void> GogStore::finish_ingest(std::string_view product_id, std::string_view build_id) {
    auto tx = db_->begin();
    ES_TRY(tx);
    // Plan po pobraniu (5d-10): nic do pobrania, całość ponownie użyta — bez tego „Do pobrania” pokazywało
    // rozmiar sprzed pobrania aż do następnej synchronizacji.
    auto p = db_->prepare(
        "UPDATE gog_products SET current_build_id = ?2, last_error = NULL, plan_download_bytes = 0, "
        "plan_reused_bytes = COALESCE(plan_total_bytes, plan_reused_bytes) WHERE product_id = ?1");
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

DbResult<std::vector<std::string>> GogStore::owned_dlcs() {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind = 'dlc' ORDER BY product_id");
    return ids(s);
}

DbResult<std::vector<std::string>> GogStore::owned_games() {
    auto s = db_->prepare(
        "SELECT product_id FROM gog_products WHERE owned = 1 AND kind = 'game' "
        "ORDER BY COALESCE(title, product_id) COLLATE NOCASE, product_id");
    return ids(s);
}

DbResult<void> GogStore::set_plan(std::string_view product_id, std::int64_t download_bytes,
                                  std::int64_t reused_bytes, std::int64_t total_bytes) {
    auto s = db_->prepare(
        "UPDATE gog_products SET plan_download_bytes = ?2, plan_reused_bytes = ?3, plan_total_bytes = ?4 "
        "WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_int(2, download_bytes));
    ES_TRY(s->bind_int(3, reused_bytes));
    ES_TRY(s->bind_int(4, total_bytes));
    return run(s);
}

DbResult<bool> GogStore::verify_completed() {
    auto s = db_->prepare("SELECT scanned_at IS NOT NULL FROM gog_verify_state WHERE id = 1");
    ES_TRY(s);
    auto row = s->step();
    ES_TRY(row);
    return *row && s->column_int(0) != 0;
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

DbResult<std::vector<GogExtraRow>> GogStore::extras(std::string_view product_id) {
    auto s = db_->prepare(
        "SELECT extra_id, name, type, size, class, decision, admin_override, unavailable FROM gog_extras "
        "WHERE product_id = ?1 ORDER BY extra_id");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    std::vector<GogExtraRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        GogExtraRow r;
        r.extra_id = s->column_text(0);
        r.name = s->column_text(1);
        r.type = s->column_text(2);
        r.size = static_cast<std::uint64_t>(s->column_int(3));
        r.cls = api::parse<api::ExtrasClass>(s->column_text(4)).value_or(api::ExtrasClass::other);
        r.decision =
            api::parse<api::ExtrasDecision>(s->column_text(5)).value_or(api::ExtrasDecision::include);
        r.admin_override = s->column_int(6) != 0;
        r.unavailable = s->column_int(7) != 0;
        out.push_back(std::move(r));
    }
}

DbResult<std::vector<GogExtraItemRow>> GogStore::all_extras(std::size_t limit) {
    auto s = db_->prepare(
        "SELECT e.product_id, coalesce(p.title, ''), e.extra_id, e.name, e.type, e.size, e.class, "
        "e.decision, "
        "e.admin_override, e.unavailable FROM gog_extras e LEFT JOIN gog_products p ON p.product_id = "
        "e.product_id "
        "ORDER BY e.decision = 'pending' DESC, coalesce(p.title, '') COLLATE NOCASE, e.name COLLATE NOCASE, "
        "e.extra_id LIMIT ?1");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, static_cast<std::int64_t>(limit)));
    std::vector<GogExtraItemRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        GogExtraItemRow r;
        r.product_id = s->column_text(0);
        r.title = s->column_text(1);
        r.extra.extra_id = s->column_text(2);
        r.extra.name = s->column_text(3);
        r.extra.type = s->column_text(4);
        r.extra.size = static_cast<std::uint64_t>(s->column_int(5));
        r.extra.cls = api::parse<api::ExtrasClass>(s->column_text(6)).value_or(api::ExtrasClass::other);
        r.extra.decision =
            api::parse<api::ExtrasDecision>(s->column_text(7)).value_or(api::ExtrasDecision::include);
        r.extra.admin_override = s->column_int(8) != 0;
        r.extra.unavailable = s->column_int(9) != 0;
        out.push_back(std::move(r));
    }
}

DbResult<bool> GogStore::set_extra_decision(std::string_view product_id, std::string_view extra_id,
                                            api::ExtrasDecision decision) {
    auto s = db_->prepare(
        "UPDATE gog_extras SET decision = ?3, admin_override = 1, unavailable = 0 "
        "WHERE product_id = ?1 AND extra_id = ?2");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, extra_id));
    ES_TRY(s->bind_text(3, api::to_string(decision)));
    ES_TRY(run(s));
    return db_->changes() > 0;
}

DbResult<void> GogStore::set_extra_unavailable(std::string_view product_id, std::string_view extra_id) {
    auto s = db_->prepare("UPDATE gog_extras SET unavailable = 1 WHERE product_id = ?1 AND extra_id = ?2");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, extra_id));
    return run(s);
}

DbResult<void> GogStore::clear_extras_unavailable(std::string_view product_id) {
    auto s = db_->prepare("UPDATE gog_extras SET unavailable = 0 WHERE product_id = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    return run(s);
}

DbResult<void> GogStore::put_extras(std::string_view product_id, std::span<const GogExtraRow> rows) {
    auto tx = db_->begin();
    ES_TRY(tx);
    auto mark = db_->prepare("UPDATE gog_extras SET size = -1 WHERE product_id = ?1");
    ES_TRY(mark);
    ES_TRY(mark->bind_text(1, product_id));
    ES_TRY(run(mark));
    auto up = db_->prepare(
        "INSERT INTO gog_extras(product_id, extra_id, name, type, size, class, decision, admin_override) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, 0) ON CONFLICT(product_id, extra_id) DO UPDATE SET "
        "name = excluded.name, type = excluded.type, size = excluded.size, "
        "class = CASE WHEN admin_override = 1 THEN class ELSE excluded.class END, "
        "decision = CASE WHEN admin_override = 1 THEN decision ELSE excluded.decision END");
    ES_TRY(up);
    for (const GogExtraRow& r : rows) {
        ES_TRY(up->reset());
        ES_TRY(up->bind_text(1, product_id));
        ES_TRY(up->bind_text(2, r.extra_id));
        ES_TRY(up->bind_text(3, r.name));
        ES_TRY(up->bind_text(4, r.type));
        ES_TRY(up->bind_int(5, static_cast<std::int64_t>(r.size)));
        ES_TRY(up->bind_text(6, api::to_string(r.cls)));
        ES_TRY(up->bind_text(7, api::to_string(r.decision)));
        ES_TRY(run(up));
    }
    auto gone = db_->prepare("DELETE FROM gog_extras WHERE product_id = ?1 AND size = -1");
    ES_TRY(gone);
    ES_TRY(gone->bind_text(1, product_id));
    ES_TRY(run(gone));
    return tx->commit();
}

DbResult<std::vector<GogExtraFileRow>> GogStore::extra_files(std::string_view product_id) {
    auto s = db_->prepare(
        "SELECT f.extra_id, f.file_id, f.api_size, f.name, f.object_id, f.chunks, o.sha256, o.size, o.state "
        "FROM gog_extra_files f JOIN file_objects o ON o.id = f.object_id WHERE f.product_id = ?1 "
        "ORDER BY f.extra_id, f.file_id");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    std::vector<GogExtraFileRow> out;
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        GogExtraFileRow r;
        r.extra_id = s->column_text(0);
        r.file_id = s->column_text(1);
        r.api_size = static_cast<std::uint64_t>(s->column_int(2));
        r.name = s->column_text(3);
        r.object_id = s->column_int(4);
        r.chunks = s->column_blob(5);
        r.sha256 = s->column_blob(6);
        r.size = static_cast<std::uint64_t>(s->column_int(7));
        r.ok = s->column_text(8) == "ok";
        out.push_back(std::move(r));
    }
}

DbResult<void> GogStore::put_extra_file(std::string_view product_id, const GogExtraFileRow& r) {
    auto s = db_->prepare(
        "INSERT INTO gog_extra_files(product_id, extra_id, file_id, api_size, name, object_id, chunks) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7) ON CONFLICT(product_id, extra_id, file_id) DO UPDATE SET "
        "api_size = excluded.api_size, name = excluded.name, object_id = excluded.object_id, "
        "chunks = excluded.chunks");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, product_id));
    ES_TRY(s->bind_text(2, r.extra_id));
    ES_TRY(s->bind_text(3, r.file_id));
    ES_TRY(s->bind_int(4, static_cast<std::int64_t>(r.api_size)));
    ES_TRY(s->bind_text(5, r.name));
    ES_TRY(s->bind_int(6, r.object_id));
    ES_TRY(s->bind_blob(7, r.chunks));
    return run(s);
}

DbResult<void> GogStore::keep_extra_files(std::string_view product_id,
                                          std::span<const std::pair<std::string, std::string>> keep) {
    auto rows = extra_files(product_id);
    ES_TRY(rows);
    auto del =
        db_->prepare("DELETE FROM gog_extra_files WHERE product_id = ?1 AND extra_id = ?2 AND file_id = ?3");
    ES_TRY(del);
    for (const GogExtraFileRow& r : *rows) {
        if (std::ranges::find(keep, std::pair{r.extra_id, r.file_id}) != keep.end()) {
            continue;
        }
        ES_TRY(del->reset());
        ES_TRY(del->bind_text(1, product_id));
        ES_TRY(del->bind_text(2, r.extra_id));
        ES_TRY(del->bind_text(3, r.file_id));
        ES_TRY(run(del));
    }
    return {};
}

}  // namespace es::srv::infra
