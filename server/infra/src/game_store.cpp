#include "es/srv/infra/game_store.hpp"

#include "store_util.hpp"

#include <boost/json.hpp>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::opt_int;
using detail::run;
using domain::Id;

DbResult<void> bind_opt_text(Statement& s, int index, const std::optional<std::string>& v) {
    return v ? s.bind_text(index, *v) : s.bind_null(index);
}

std::optional<std::string> opt_text(const Statement& s, int col) {
    return s.column_is_null(col) ? std::nullopt : std::optional<std::string>(s.column_text(col));
}

std::string genres_json(const std::vector<std::string>& genres) {
    boost::json::array arr;
    for (const std::string& g : genres) {
        arr.emplace_back(g);
    }
    return boost::json::serialize(arr);
}

}  // namespace

DbResult<void> GameStore::save_meta(Id game_id, const api::GameMeta& meta) {
    auto s = db_->prepare(
        "INSERT INTO game_meta(game_id, developer, publisher, genres_json, release_date, serial) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(game_id) DO UPDATE SET developer = excluded.developer, "
        "publisher = excluded.publisher, genres_json = excluded.genres_json, "
        "release_date = excluded.release_date, serial = excluded.serial");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
        ES_TRY(bind_opt_text(*s, 2, meta.developer));
        ES_TRY(bind_opt_text(*s, 3, meta.publisher));
        ES_TRY(bind_opt_text(
            *s, 4, meta.genres ? std::optional<std::string>(genres_json(*meta.genres)) : std::nullopt));
        ES_TRY(bind_opt_text(*s, 5, meta.release_date));
        ES_TRY(bind_opt_text(*s, 6, meta.serial));
    }
    return run(s);
}

DbResult<std::optional<api::GameMeta>> GameStore::meta(Id game_id) {
    auto s = db_->prepare(
        "SELECT developer, publisher, genres_json, release_date, serial FROM game_meta WHERE game_id = ?1");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
    }
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    if (!*row) {
        return std::nullopt;
    }
    api::GameMeta m;
    const auto shown = [&](int column) {
        auto text = opt_text(*s, column);
        return text ? std::optional(api::clean_text(*text)) : std::nullopt;
    };
    m.developer = shown(0);
    m.publisher = shown(1);
    if (const auto g = opt_text(*s, 2)) {
        m.genres = detail::shown_list(*g);
    }
    m.release_date = opt_text(*s, 3);
    m.serial = opt_text(*s, 4);
    return m;
}

DbResult<void> GameStore::save_ext_id(Id game_id, api::GameSource source, std::string_view ext_id) {
    auto del = db_->prepare("DELETE FROM game_ext_ids WHERE game_id = ?1 AND source = ?2");
    if (del) {
        ES_TRY(del->bind_int(1, game_id));
        ES_TRY(del->bind_text(2, api::to_string(source)));
    }
    ES_TRY(run(del));
    auto ins = db_->prepare("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(?1, ?2, ?3)");
    if (ins) {
        ES_TRY(ins->bind_int(1, game_id));
        ES_TRY(ins->bind_text(2, api::to_string(source)));
        ES_TRY(ins->bind_text(3, ext_id));
    }
    return run(ins);
}

DbResult<std::vector<std::pair<api::GameSource, std::string>>> GameStore::ext_ids(Id game_id) {
    auto s = db_->prepare("SELECT source, ext_id FROM game_ext_ids WHERE game_id = ?1 ORDER BY source");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
    }
    std::vector<std::pair<api::GameSource, std::string>> out;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        if (const auto source = api::parse<api::GameSource>(s->column_text(0))) {
            out.emplace_back(*source, s->column_text(1));
        }
    }
}

DbResult<std::optional<Id>> GameStore::game_by_ext_id(api::GameSource source, std::string_view ext_id) {
    auto s = db_->prepare("SELECT game_id FROM game_ext_ids WHERE source = ?1 AND ext_id = ?2");
    if (s) {
        ES_TRY(s->bind_text(1, api::to_string(source)));
        ES_TRY(s->bind_text(2, ext_id));
    }
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    if (!*row) {
        return std::nullopt;
    }
    return s->column_int(0);
}

DbResult<void> GameStore::save_description(Id game_id, const DescriptionRow& row) {
    auto s = db_->prepare(
        "INSERT INTO descriptions(game_id, source, lang, text_raw, text_resolved, blocks_json, ref_state, "
        "resolved_from, fetched_at, checked_at) VALUES(?1, ?2, ?3, ?4, NULL, ?5, ?6, ?7, ?8, ?9) "
        "ON CONFLICT(game_id, source, lang) DO UPDATE SET text_raw = excluded.text_raw, "
        "blocks_json = excluded.blocks_json, ref_state = excluded.ref_state, "
        "resolved_from = excluded.resolved_from, fetched_at = excluded.fetched_at, "
        "checked_at = excluded.checked_at");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
        ES_TRY(s->bind_text(2, api::to_string(row.source)));
        ES_TRY(s->bind_text(3, row.lang));
        ES_TRY(s->bind_text(4, row.text_raw));
        ES_TRY(s->bind_text(5, row.blocks_json));
        ES_TRY(s->bind_text(6, api::to_string(row.ref_state)));
        ES_TRY(bind_opt_text(*s, 7, row.resolved_from));
        ES_TRY(row.fetched_at ? s->bind_int(8, *row.fetched_at) : s->bind_null(8));
        ES_TRY(row.checked_at ? s->bind_int(9, *row.checked_at) : s->bind_null(9));
    }
    return run(s);
}

DbResult<std::vector<DescriptionRow>> GameStore::descriptions(Id game_id) {
    auto s = db_->prepare(
        "SELECT source, lang, text_raw, blocks_json, ref_state, resolved_from, fetched_at, checked_at "
        "FROM descriptions WHERE game_id = ?1 ORDER BY source, lang");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
    }
    std::vector<DescriptionRow> out;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        const auto source = api::parse<api::DescriptionSource>(s->column_text(0));
        const auto state = api::parse<api::DescriptionRefState>(s->column_text(4));
        if (!source || !state) {
            continue;  // CHECK w schemacie wyklucza; obrona przed bazą z innej wersji
        }
        DescriptionRow r;
        r.source = *source;
        r.lang = s->column_text(1);
        r.text_raw = s->column_is_null(2) ? std::string{} : s->column_text(2);
        r.blocks_json = s->column_is_null(3) ? std::string{} : s->column_text(3);
        r.ref_state = *state;
        r.resolved_from = opt_text(*s, 5);
        r.fetched_at = opt_int(*s, 6);
        r.checked_at = opt_int(*s, 7);
        out.push_back(std::move(r));
    }
}

DbResult<std::vector<std::string>> GameStore::account_languages() {
    auto s = db_->prepare("SELECT DISTINCT j.value FROM user_prefs, json_each(rom_languages_json) j");
    if (!s) {
        return std::unexpected(s.error());
    }
    std::vector<std::string> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        out.push_back(s->column_text(0));
    }
}

DbResult<void> GameStore::set_description_choice(Id game_id, std::optional<api::DescriptionSource> source) {
    auto s = db_->prepare(
        "INSERT INTO description_choice(game_id, source) VALUES(?1, ?2) "
        "ON CONFLICT(game_id) DO UPDATE SET source = excluded.source");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
        ES_TRY(source ? s->bind_text(2, api::to_string(*source)) : s->bind_null(2));
    }
    return run(s);
}

DbResult<std::optional<api::DescriptionSource>> GameStore::description_choice(Id game_id) {
    auto s = db_->prepare("SELECT source FROM description_choice WHERE game_id = ?1");
    if (s) {
        ES_TRY(s->bind_int(1, game_id));
    }
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    if (!*row || s->column_is_null(0)) {
        return std::nullopt;
    }
    return api::parse<api::DescriptionSource>(s->column_text(0));
}

}  // namespace es::srv::infra
