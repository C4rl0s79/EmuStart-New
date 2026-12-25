#include "es/srv/infra/library_store.hpp"

#include "store_util.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <span>
#include <string>
#include <utility>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::opt_int;
using detail::run;
using domain::Game;
using domain::Id;

constexpr std::string_view kEntityGame = "game";
// Klucz gry (5c-29): źródło gry + numer platformy tego źródła z `game_ext_ids` (gra w zapytaniu ma alias
// `g`). Jedna reguła dla wszystkich zapytań biblioteki.
#define ES_GAME_KEY                                                                                  \
    "(SELECT g.source || ':' || e.ext_id FROM game_ext_ids e WHERE e.game_id = g.id AND e.source = " \
    "g.source)"
// Dane do filtrów i sortowania listy, z wydaniami dołączonymi do gry; stoją zaraz po kluczu gry.
#define ES_GAME_FACETS                                                                                  \
    ", (SELECT m.genres_json FROM game_meta m WHERE m.game_id = g.id)"                                  \
    ", (SELECT m.players FROM game_meta m WHERE m.game_id = g.id)"                                      \
    ", (SELECT m.developer FROM game_meta m WHERE m.game_id = g.id)"                                    \
    ", (SELECT json_group_array(DISTINCT r.value) FROM rom_variants v, json_each(v.regions_json) r "    \
    "WHERE v.game_id IN (SELECT x.id FROM games x WHERE x.id = g.id OR x.main_id = g.id))"              \
    ", COALESCE((SELECT MAX(v.size) FROM rom_variants v "                                               \
    "WHERE v.game_id IN (SELECT x.id FROM games x WHERE x.id = g.id OR x.main_id = g.id)), "            \
    "(SELECT SUM(m.size) FROM packages p JOIN package_versions pv ON pv.package_id = p.id AND "         \
    "pv.state = 'current' JOIN version_units u ON u.version_id = pv.id JOIN manifests m ON m.sha256 = " \
    "u.manifest_sha256 WHERE p.game_id = g.id AND p.kind = 'gog_game'))"
constexpr std::string_view kOpUpsert = "upsert";
constexpr std::string_view kOpDelete = "delete";

// Kolumny gry w stałej kolejności (od `first`): id, source, system_id, title, sort_title, year, flags,
// cover_sha256, rev, deleted, klucz gry (`ES_GAME_KEY`), gatunki, gracze, producent,
// regiony, rozmiar.
Game read_game(const Statement& s, int first) {
    Game g;
    g.id = s.column_int(first);
    g.source = api::parse<api::GameSource>(s.column_text(first + 1)).value_or(api::GameSource::gog);
    if (!s.column_is_null(first + 2)) {
        g.system_id = s.column_text(first + 2);
    }
    g.title = s.column_text(first + 3);
    g.sort_title = s.column_text(first + 4);
    if (const auto year = opt_int(s, first + 5)) {
        g.year = static_cast<int>(*year);
    }
    g.flags = static_cast<std::uint32_t>(s.column_int(first + 6));
    if (!s.column_is_null(first + 7)) {
        const std::vector<std::byte> blob = s.column_blob(first + 7);
        if (blob.size() == 32) {
            domain::Sha256 digest{};
            std::memcpy(digest.data(), blob.data(), digest.size());
            g.cover_sha256 = digest;
        }
    }
    g.rev = s.column_int(first + 8);
    g.deleted = s.column_int(first + 9) != 0;
    g.key = s.column_is_null(first + 10) ? std::string() : s.column_text(first + 10);
    if (!s.column_is_null(first + 11)) {
        g.genres = detail::parse_genres(s.column_text(first + 11)).value_or(std::vector<std::string>{});
    }
    if (const auto players = opt_int(s, first + 12)) {
        g.players = static_cast<int>(*players);
    }
    // Opis z zewnątrz: tekst, którego klient by nie przyjął, nie może zatrzymać całej strony biblioteki.
    if (std::string dev = s.column_text(first + 13);
        !dev.empty() && dev.size() <= 256 &&
        std::ranges::none_of(dev, [](unsigned char c) { return c < 0x20U || c == 0x7FU; })) {
        g.developer = std::move(dev);
    }
    if (!s.column_is_null(first + 14)) {
        g.regions = detail::parse_genres(s.column_text(first + 14)).value_or(std::vector<std::string>{});
        g.regions.resize(std::min<std::size_t>(g.regions.size(), 16));
    }
    if (const auto size = opt_int(s, first + 15); size && *size > 0) {
        g.size = *size;
    }
    return g;
}

DbError invalid_game(std::string message) {
    return DbError{DbErrc::constraint, 0, std::move(message)};
}

// Nowy wpis dziennika dla gry: stary wiersz znika, nowy dostaje kolejny `rev`.
DbResult<std::int64_t> log_change(Database& db, Id id, std::string_view op) {
    auto del = db.prepare("DELETE FROM change_log WHERE entity = ?1 AND entity_id = ?2");
    if (del) {
        ES_TRY(del->bind_text(1, kEntityGame));
        ES_TRY(del->bind_int(2, id));
    }
    ES_TRY(run(del));
    auto ins = db.prepare("INSERT INTO change_log(entity, entity_id, op) VALUES(?1, ?2, ?3)");
    if (ins) {
        ES_TRY(ins->bind_text(1, kEntityGame));
        ES_TRY(ins->bind_int(2, id));
        ES_TRY(ins->bind_text(3, op));
    }
    ES_TRY(run(ins));
    const std::int64_t rev = db.last_insert_rowid();
    auto upd = db.prepare("UPDATE games SET rev = ?1 WHERE id = ?2");
    if (upd) {
        ES_TRY(upd->bind_int(1, rev));
        ES_TRY(upd->bind_int(2, id));
    }
    ES_TRY(run(upd));
    return rev;
}

}  // namespace

DbResult<Game> LibraryStore::save_game(Game game, std::optional<std::string_view> ext_id) {
    if (game.title.empty() || game.sort_title.empty()) {
        return std::unexpected(invalid_game("gra bez tytułu"));
    }
    if (game.year && (*game.year < 1950 || *game.year > 2100)) {
        return std::unexpected(invalid_game("rok spoza 1950–2100"));
    }
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    auto bind_fields = [&](Statement& s) -> DbResult<void> {
        ES_TRY(s.bind_text(1, api::to_string(game.source)));
        ES_TRY(game.system_id ? s.bind_text(2, *game.system_id) : s.bind_null(2));
        ES_TRY(s.bind_text(3, game.title));
        ES_TRY(s.bind_text(4, game.sort_title));
        ES_TRY(game.year ? s.bind_int(5, *game.year) : s.bind_null(5));
        ES_TRY(s.bind_int(6, game.flags));
        ES_TRY(game.cover_sha256 ? s.bind_blob(7, std::as_bytes(std::span(*game.cover_sha256)))
                                 : s.bind_null(7));
        return {};
    };
    if (game.id == 0) {
        auto ins = db_->prepare(
            "INSERT INTO games(source, system_id, title, sort_title, year, flags, cover_sha256, rev, "
            "deleted) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, 0, 0)");
        if (ins) {
            ES_TRY(bind_fields(*ins));
        }
        ES_TRY(run(ins));
        game.id = db_->last_insert_rowid();
    } else {
        auto upd = db_->prepare(
            "UPDATE games SET source = ?1, system_id = ?2, title = ?3, sort_title = ?4, year = ?5, flags = "
            "?6, "
            "cover_sha256 = ?7, deleted = 0 WHERE id = ?8");
        if (upd) {
            ES_TRY(bind_fields(*upd));
            ES_TRY(upd->bind_int(8, game.id));
        }
        ES_TRY(run(upd));
        if (db_->changes() == 0) {
            return std::unexpected(invalid_game("brak gry o tym id"));
        }
    }
    if (ext_id) {
        auto del = db_->prepare("DELETE FROM game_ext_ids WHERE game_id = ?1 AND source = ?2");
        if (del) {
            ES_TRY(del->bind_int(1, game.id));
            ES_TRY(del->bind_text(2, api::to_string(game.source)));
        }
        ES_TRY(run(del));
        auto ext = db_->prepare("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES(?1, ?2, ?3)");
        if (ext) {
            ES_TRY(ext->bind_int(1, game.id));
            ES_TRY(ext->bind_text(2, api::to_string(game.source)));
            ES_TRY(ext->bind_text(3, *ext_id));
        }
        ES_TRY(run(ext));
        game.key = std::string(api::to_string(game.source)) + ":" + std::string(*ext_id);
    }
    auto rev = log_change(*db_, game.id, kOpUpsert);
    if (!rev) {
        return std::unexpected(rev.error());
    }
    ES_TRY(tx->commit());
    game.rev = *rev;
    game.deleted = false;
    return game;
}

DbResult<bool> LibraryStore::delete_game(Id id) {
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    auto upd = db_->prepare("UPDATE games SET deleted = 1 WHERE id = ?1 AND deleted = 0");
    if (upd) {
        ES_TRY(upd->bind_int(1, id));
    }
    ES_TRY(run(upd));
    if (db_->changes() == 0) {
        return false;
    }
    ES_TRY(log_change(*db_, id, kOpDelete));
    ES_TRY(tx->commit());
    return true;
}

DbResult<void> LibraryStore::log_game(Id id, bool deleted) {
    ES_TRY(log_change(*db_, id, deleted ? kOpDelete : kOpUpsert));
    return {};
}

DbResult<void> LibraryStore::touch_game(Id id) {
    auto s = db_->prepare(
        "SELECT id FROM games WHERE deleted = 0 AND main_id IS NULL AND "
        "id = (SELECT COALESCE(main_id, id) FROM games WHERE id = ?1)");
    if (s) {
        ES_TRY(s->bind_int(1, id));
    }
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    if (!*row) {
        return {};
    }
    const Id shown = s->column_int(0);
    ES_TRY(s->reset());
    return log_game(shown, false);
}

DbResult<std::optional<Game>> LibraryStore::find_game(Id id) {
    auto s = db_->prepare(
        "SELECT id, source, system_id, title, sort_title, year, flags, cover_sha256, rev, "
        "deleted, " ES_GAME_KEY ES_GAME_FACETS " FROM games g WHERE id = ?1");
    if (s) {
        ES_TRY(s->bind_int(1, id));
    }
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    return *row ? std::optional<Game>(read_game(*s, 0)) : std::nullopt;
}

DbResult<std::int64_t> LibraryStore::server_rev() {
    auto s = db_->prepare("SELECT COALESCE(MAX(rev), 0) FROM change_log");
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    return *row ? s->column_int(0) : 0;
}

DbResult<std::int64_t> LibraryStore::min_rev() {
    auto s = db_->prepare("SELECT value FROM settings WHERE key = 'library.min_rev'");
    auto row = first_row(s);
    if (!row) {
        return std::unexpected(row.error());
    }
    if (!*row || s->column_is_null(0)) {
        return 0;
    }
    const std::string text = s->column_text(0);
    std::int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (ec != std::errc{} || ptr != text.data() + text.size() || v < 0) {
        return std::unexpected(DbError{DbErrc::constraint, 0, "settings library.min_rev nie jest liczbą"});
    }
    return v;
}

DbResult<std::vector<Game>> LibraryStore::snapshot(Id after_id, std::size_t limit) {
    auto s = db_->prepare(
        "SELECT id, source, system_id, title, sort_title, year, flags, cover_sha256, rev, "
        "deleted, " ES_GAME_KEY ES_GAME_FACETS
        " FROM games g WHERE deleted = 0 AND main_id IS NULL AND id > ?1 ORDER BY id LIMIT ?2");
    if (s) {
        ES_TRY(s->bind_int(1, after_id));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(limit)));
    }
    std::vector<Game> out;
    out.reserve(std::min<std::size_t>(limit, 5001));
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        out.push_back(read_game(*s, 0));
    }
}

DbResult<api::ReleasePage> LibraryStore::releases(Id after_id, std::size_t limit) {
    auto s = db_->prepare(
        "SELECT g.id, g.title, " ES_GAME_KEY
        ", (SELECT 'emu:' || e.ext_id FROM game_ext_ids e WHERE e.game_id = g.main_id AND e.source = 'emu') "
        "FROM games g WHERE g.deleted = 0 AND g.source = 'emu' AND g.main_id IS NOT NULL AND g.id > ?1 "
        "ORDER BY g.id LIMIT ?2");
    if (s) {
        ES_TRY(s->bind_int(1, after_id));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(limit) + 1));
    }
    api::ReleasePage out;
    out.rev = after_id;
    for (std::size_t n = 0;; ++n) {
        auto row = first_row(s);
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        if (n == limit) {
            out.more = true;
            return out;
        }
        out.rev = s->column_int(0);
        if (!s->column_is_null(2) && !s->column_is_null(3)) {
            out.items.push_back({s->column_text(2), s->column_text(3), s->column_text(1)});
        }
    }
}

DbResult<std::vector<ChangeRow>> LibraryStore::changes_since(std::int64_t after_rev, std::size_t limit) {
    auto s = db_->prepare(
        "SELECT c.rev, c.entity_id, c.op, "
        "g.id, g.source, g.system_id, g.title, g.sort_title, g.year, g.flags, g.cover_sha256, g.rev, "
        "(g.deleted <> 0 OR g.main_id IS NOT NULL), " ES_GAME_KEY ES_GAME_FACETS
        " FROM change_log c LEFT JOIN games g ON g.id = c.entity_id "
        "WHERE c.entity = 'game' AND c.rev > ?1 ORDER BY c.rev LIMIT ?2");
    if (s) {
        ES_TRY(s->bind_int(1, after_rev));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(limit)));
    }
    std::vector<ChangeRow> out;
    out.reserve(std::min<std::size_t>(limit, 5001));
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!*row) {
            return out;
        }
        ChangeRow c;
        c.rev = s->column_int(0);
        c.id = s->column_int(1);
        // Klucz zostaje także po usunięciu gry (wiersz `games` z `deleted = 1` i numery platformy nie
        // znikają).
        c.key = s->column_is_null(13) ? std::string() : s->column_text(13);
        if (s->column_text(2) != kOpDelete && !s->column_is_null(3)) {
            Game g = read_game(*s, 3);
            if (!g.deleted) {
                c.game = std::move(g);
            }
        }
        out.push_back(std::move(c));
    }
}

}  // namespace es::srv::infra
