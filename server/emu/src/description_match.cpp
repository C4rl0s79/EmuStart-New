#include "es/srv/emu/description_match.hpp"

#include "es/srv/emu/launchbox.hpp"
#include "es/srv/infra/audit_store.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace {

using api::ErrorCode;

struct Game {
    std::int64_t id = 0;
    std::string title;
    std::string platform;
    std::optional<std::string> manual;
};

std::expected<Game, ErrorCode> find_game(db::Database& db, std::string_view key) {
    auto s = db.prepare(
        "SELECT g.id, g.title, coalesce(s.launchbox_platform, ''), m.title FROM game_ext_ids e "
        "JOIN games g ON g.id = e.game_id LEFT JOIN systems s ON s.id = g.system_id "
        "LEFT JOIN description_match m ON m.game_id = g.id "
        "WHERE e.source = 'emu' AND 'emu:' || e.ext_id = ?1 AND g.source = 'emu' AND g.deleted = 0");
    if (!s || !s->bind_text(1, key)) {
        return std::unexpected(ErrorCode::internal);
    }
    const auto row = s->step();
    if (!row) {
        return std::unexpected(ErrorCode::internal);
    }
    if (!*row) {
        return std::unexpected(ErrorCode::not_found);
    }
    return Game{s->column_int(0), s->column_text(1), s->column_text(2),
                s->column_is_null(3) ? std::nullopt : std::optional(s->column_text(3))};
}

// Słowa w kształcie kluczy, bez oznaczeń w nawiasach i przedimków.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    int depth = 0;
    const auto flush = [&] {
        std::string key = launchbox_key(std::exchange(word, {}));
        if (!key.empty() && key != "the" && key != "a" && key != "an" && !std::ranges::contains(out, key)) {
            out.push_back(std::move(key));
        }
    };
    for (const char c : text) {
        if (c == '(' || c == '[') {
            ++depth;
        } else if ((c == ')' || c == ']') && depth > 0) {
            --depth;
        } else if (c == ' ' || c == '-' || c == ':' || c == ',') {
            flush();
        } else if (depth == 0) {
            word.push_back(c);
        }
    }
    flush();
    return out;
}

}  // namespace

db::DbResult<std::string> description_match_rev(db::Database& db) {
    auto rev = db.query_text("SELECT value FROM settings WHERE key = 'description.match_rev'");
    if (!rev) {
        return std::unexpected(std::move(rev.error()));
    }
    return std::move(*rev).value_or("0");
}

std::expected<api::DescriptionCandidates, ErrorCode> find_description(db::Database& db,
                                                                      std::string_view game_key,
                                                                      const std::string& query) {
    const auto game = find_game(db, game_key);
    if (!game) {
        return std::unexpected(game.error());
    }
    api::DescriptionCandidates out{game->manual.value_or(game->title), game->manual.has_value(), {}};
    const std::string& wanted = query.empty() ? out.title : query;
    const std::vector<std::string> words = words_of(wanted);
    const std::string whole = launchbox_key(wanted);
    if (words.empty()) {
        return out;
    }
    auto s = db.prepare("SELECT key, id, name, year FROM launchbox_names WHERE platform = ?1");
    if (!s || !s->bind_text(1, game->platform)) {
        return std::unexpected(ErrorCode::internal);
    }
    using Rank = std::tuple<bool, std::ptrdiff_t, std::size_t>;  // inny klucz, minus trafione słowa, długość
    std::map<std::int64_t, std::pair<Rank, api::DescriptionCandidate>> found;
    for (;;) {
        const auto row = s->step();
        if (!row) {
            return std::unexpected(ErrorCode::internal);
        }
        if (!*row) {
            break;
        }
        const std::string key = s->column_text(0);
        const auto hits = std::ranges::count_if(words, [&](const std::string& w) { return key.contains(w); });
        if (static_cast<std::size_t>(hits) * 2 < words.size() || hits == 0) {
            continue;
        }
        const Rank rank{key != whole, -hits, key.size()};
        const std::int64_t id = s->column_int(1);
        if (const auto it = found.find(id); it != found.end() && it->second.first <= rank) {
            continue;
        }
        found.insert_or_assign(
            id,
            std::pair{rank, api::DescriptionCandidate{
                                id, s->column_text(2),
                                s->column_is_null(3) ? std::nullopt
                                                     : std::optional(static_cast<int>(s->column_int(3)))}});
    }
    std::vector<std::pair<Rank, api::DescriptionCandidate>> sorted;
    sorted.reserve(found.size());
    for (auto& [id, one] : found) {
        sorted.push_back(std::move(one));
    }
    std::ranges::stable_sort(sorted, {}, [](const auto& one) { return one.first; });
    for (auto& [rank, one] : sorted) {
        if (out.items.size() == api::kMaxDescriptionCandidates) {
            break;
        }
        out.items.push_back(std::move(one));
    }
    return out;
}

std::expected<void, ErrorCode> set_description_match(db::Database& db, std::string_view game_key,
                                                     const api::DescriptionMatch& match,
                                                     std::string_view actor, std::int64_t now_ms) {
    const auto game = find_game(db, game_key);
    if (!game) {
        return std::unexpected(game.error());
    }
    std::string title = match.title;
    if (match.id) {
        auto known = db.prepare("SELECT name FROM launchbox_names WHERE platform = ?1 AND id = ?2 LIMIT 1");
        if (!known || !known->bind_text(1, game->platform) || !known->bind_int(2, *match.id)) {
            return std::unexpected(ErrorCode::internal);
        }
        const auto row = known->step();
        if (!row) {
            return std::unexpected(ErrorCode::internal);
        }
        if (!*row) {
            return std::unexpected(ErrorCode::validation_failed);
        }
        title = known->column_text(0);
    }
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected(ErrorCode::internal);
    }
    const auto run = [&](db::Sql sql) {
        auto s = db.prepare(sql);
        return s && s->bind_int(1, game->id) && s->step();
    };
    bool saved = false;
    if (title.empty()) {
        saved = run(db::Sql("DELETE FROM description_match WHERE game_id = ?1"));
    } else {
        auto s = db.prepare(
            "INSERT OR REPLACE INTO description_match(game_id, title, launchbox_id) VALUES(?1, ?2, ?3)");
        saved = s && s->bind_int(1, game->id) && s->bind_text(2, title) &&
                (match.id ? s->bind_int(3, *match.id) : s->bind_null(3)) && s->step();
    }
    const std::string changed = std::string(game_key) + " " + title;
    if (!saved ||
        !db.execute(
            "INSERT INTO settings(key, value) VALUES('description.match_rev', '1') ON CONFLICT(key) DO "
            "UPDATE SET value = CAST(CAST(value AS INTEGER) + 1 AS TEXT)") ||
        !run(db::Sql("DELETE FROM descriptions WHERE game_id = ?1 AND source IN ('launchbox', 'igdb')")) ||
        !run(db::Sql("DELETE FROM igdb_search WHERE game IN (SELECT 'emu:' || ext_id FROM game_ext_ids WHERE "
                     "game_id = ?1 AND source = 'emu')")) ||
        !infra::AuditStore(db).record(
            infra::AuditEntry{now_ms, actor, "description.match", std::nullopt, std::nullopt, changed}) ||
        !tx->commit()) {
        return std::unexpected(ErrorCode::internal);
    }
    return {};
}

}  // namespace es::srv::emu
