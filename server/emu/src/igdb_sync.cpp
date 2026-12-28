#include "es/srv/emu/igdb_sync.hpp"

#include "es/srv/app/db_lock.hpp"
#include "es/srv/domain/description.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <boost/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#define ES_TRY(expr)                                  \
    do {                                              \
        if (auto&& es_try_r = (expr); !es_try_r) {    \
            return std::unexpected(es_try_r.error()); \
        }                                             \
    } while (false)

namespace es::srv::emu {

namespace {

constexpr std::int64_t kDay = 24LL * 3600 * 1000;
// Zadania idą po kolei, a IGDB przyjmuje 4 zapytania na sekundę: tyle tytułów to zwykle do pół minuty, więc
// gracz czekający na grę nie czeka na setki zapytań.
constexpr std::size_t kTitles = 40;
constexpr std::int64_t kSearchAgain = 30 * kDay;  // „brak serii” wygasa: serwisom przybywa danych

// Gry z listy biblioteki (bez wersji innych gier i dem WHDLoad, których tytuł bywa taki sam jak tytuł gry) i
// gry ze Steama, o które pytali klienci. `bare` = gra biblioteki bez opisu z innego źródła (`NOT IN` jest tu
// 6 razy szybsze niż `NOT EXISTS`). `due` = bez znanej serii albo bez opisu, nowa albo z minionym terminem.
#define ES_IGDB_GAMES                                                                                     \
    "WITH g AS (SELECT id, title, coalesce(system_id, '') AS system, source, (SELECT x.source || ':' || " \
    "e.ext_id FROM game_ext_ids e WHERE e.game_id = x.id AND e.source = x.source) AS key, x.id NOT IN ("  \
    "SELECT game_id FROM descriptions WHERE blocks_json <> '[]') AS bare FROM games x "                   \
    "WHERE deleted = 0 AND main_id IS NULL AND coalesce(system_id, '') <> 'amigawhddemos' "               \
    "UNION ALL SELECT 0, title, '', 'steam', game, 0 FROM igdb_titles), "                                 \
    "q AS (SELECT g.*, s.retry_at, (s.game IS NULL OR coalesce(s.retry_at <= ?1, 0)) AND (bare OR NOT "   \
    "EXISTS(SELECT 1 FROM game_series r WHERE r.target = g.key AND r.user_id = 0 AND (r.series <> '[]' "  \
    "OR r.grps <> '[]'))) AS due FROM g LEFT JOIN igdb_search s ON s.game = g.key WHERE g.key IS NOT NULL) "
// NOLINTEND(cppcoreguidelines-macro-usage)

struct Queue {
    std::vector<catalog::SeriesGame> games;
    std::map<std::string, std::int64_t> bare;  // klucz → numer gry bez opisu
    std::int64_t due = 0;
    std::int64_t total = 0;
};

db::DbResult<Queue> next_games(db::Database& db, std::int64_t now_ms) {
    Queue out;
    std::vector<std::int64_t> ids;
    auto count = db.prepare(ES_IGDB_GAMES "SELECT count(*), coalesce(sum(due), 0) FROM q");
    ES_TRY(count);
    ES_TRY(count->bind_int(1, now_ms));
    ES_TRY(count->step());
    out.total = count->column_int(0);
    out.due = count->column_int(1);
    if (out.due == 0) {
        return out;
    }
    // Najpierw nowe: na przemian Steam (gracz właśnie pyta) i biblioteka, z niej GOG; paczka, która się nie
    // udała, wraca na koniec.
    auto s =
        db.prepare(ES_IGDB_GAMES
                   "SELECT id, key, title, system, bare FROM q WHERE due ORDER BY coalesce(retry_at, 0), "
                   "row_number() OVER (PARTITION BY coalesce(retry_at, 0), source = 'steam' ORDER BY "
                   "source = 'emu', id, key), source <> 'steam' LIMIT 40");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now_ms));
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            break;
        }
        ids.push_back(s->column_int(0));
        out.games.push_back({s->column_text(1), s->column_text(2), s->column_text(3), {}});
        if (s->column_int(4) != 0) {
            out.bare.emplace(s->column_text(1), ids.back());
        }
    }
    std::size_t titles = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto other =
            db.prepare("SELECT DISTINCT title FROM games WHERE main_id = ?1 AND deleted = 0 ORDER BY title");
        ES_TRY(other);
        ES_TRY(other->bind_int(1, ids[i]));
        for (;;) {
            auto row = other->step();
            ES_TRY(row);
            if (!*row) {
                break;
            }
            out.games[i].others.push_back(other->column_text(0));
        }
        titles += 1 + out.games[i].others.size();
        if (titles > kTitles && i > 0) {
            out.games.resize(i);
            break;
        }
    }
    return out;
}

db::DbResult<void> remember(db::Database& db, const std::string& game, std::int64_t retry_at) {
    auto s = db.prepare("INSERT OR REPLACE INTO igdb_search(game, retry_at) VALUES(?1, nullif(?2, 0))");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, game));
    ES_TRY(s->bind_int(2, retry_at));
    ES_TRY(s->step());
    return {};
}

// Znany wynik wspólny: 0 = brak, 1 = tylko data, 2 = seria.
db::DbResult<int> known_level(db::Database& db, const std::string& game) {
    auto s = db.prepare(
        "SELECT CASE WHEN series <> '[]' OR grps <> '[]' THEN 2 ELSE released <> 0 END FROM game_series "
        "WHERE target = ?1 AND user_id = 0");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, game));
    auto row = s->step();
    ES_TRY(row);
    return *row ? static_cast<int>(s->column_int(0)) : 0;
}

db::DbResult<catalog::SeriesParents> known_parents(db::Database& db) {
    catalog::SeriesParents out;
    auto s = db.prepare(
        "SELECT target, series FROM game_series WHERE user_id = 0 AND target >= 'series:' AND target < "
        "'series;' AND series IS NOT NULL");
    ES_TRY(s);
    for (;;) {
        auto row = s->step();
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        boost::system::error_code ec;
        const auto names = boost::json::parse(s->column_text(1), ec);
        if (ec || !names.is_array()) {
            continue;
        }
        const std::string child = s->column_text(0).substr(api::kSeriesTarget.size());
        for (const auto& n : names.get_array()) {
            if (n.is_string()) {
                catalog::add_parent(out, child, std::string(n.get_string()));
            }
        }
    }
}

using Texts = std::map<std::string, std::string>;  // `slug` → opis

// Opis edycji, a gdy go nie ma, gry bazowej.
const std::string* text_of(const catalog::SeriesInfo& g, const Texts& texts) {
    auto it = texts.find(g.slug);
    if (it == texts.end()) {
        it = texts.find(g.base_slug);
    }
    return it == texts.end() ? nullptr : &it->second;
}

db::DbResult<void> save(db::Database& db, const Queue& queue, const catalog::SeriesFound& found,
                        const Texts& texts, std::int64_t now_ms) {
    api::GameSeriesReport report;
    for (const catalog::SeriesInfo& g : found.games) {
        // Komputer gracza mógł zapisać wynik w czasie zapytań: znana seria zostaje, a data nie znika.
        auto known = known_level(db, g.id);
        ES_TRY(known);
        const bool none = g.series.empty() && g.groups.empty();
        if (*known == 2 || (*known == 1 && none && g.order == 0)) {
            continue;
        }
        report.items.push_back(catalog::series_entry(g));
    }
    if (!found.parents.empty()) {
        auto known = known_parents(db);
        ES_TRY(known);
        for (api::GameSeries& e : catalog::parent_entries(found.parents, *known)) {
            report.items.push_back(std::move(e));
        }
    }
    const std::filesystem::path no_files;  // serie leżą tylko w bazie
    if (auto r = infra::MediaStore(no_files, db).save_series(0, report, true); !r) {
        return std::unexpected(db::DbError{db::DbErrc::sql_error, 0, r.error().message});
    }
    auto tx = db.begin();
    ES_TRY(tx);
    for (const catalog::SeriesInfo& g : found.games) {
        bool none = g.series.empty() && g.groups.empty();
        if (const auto game = queue.bare.find(g.id); game != queue.bare.end()) {
            const std::string* text = text_of(g, texts);
            const auto blocks = text == nullptr ? std::vector<api::DescriptionBlock>{}
                                                : domain::sanitize_description(domain::text_as_html(*text));
            if (blocks.empty()) {
                none = true;  // opis może się w IGDB pojawić
            } else {
                infra::DescriptionRow row;
                row.source = api::DescriptionSource::igdb;
                row.lang = "en";
                row.text_raw = *text;
                row.blocks_json = api::to_json(blocks);
                row.fetched_at = now_ms;
                row.checked_at = now_ms;
                ES_TRY(infra::GameStore(db).save_description(game->second, row));
            }
        }
        ES_TRY(remember(db, g.id, none ? now_ms + kSearchAgain : 0));
    }
    return tx->commit();
}

}  // namespace

app::JobStep igdb_step(app::JobContext& c, db::Database& db, const catalog::IgdbQuery& query,
                       const catalog::ArtSend& send, std::int64_t now_ms) {
    if (!query) {
        return {};
    }
    const auto db_retry = [] { return app::JobStep{app::JobOutcome::retry, "dane z IGDB: baza"}; };
    const auto queue = next_games(db, now_ms);
    if (!queue || !c.set_progress(queue->total - queue->due, queue->total)) {
        return db_retry();
    }
    if (queue->games.empty()) {
        return {};
    }
    Texts texts;
    const auto found = app::DbLock::unlocked([&]() -> catalog::SeriesResult {
        auto series = catalog::recognise_series(query, send, queue->games);
        if (!series || series->partial) {
            return series;
        }
        std::vector<std::string> slugs;
        for (const catalog::SeriesInfo& g : series->games) {
            if (queue->bare.contains(g.id)) {
                slugs.push_back(g.slug);
                slugs.push_back(g.base_slug);
            }
        }
        auto answer = catalog::igdb_texts(query, slugs);
        if (!answer) {
            return std::unexpected(answer.error());
        }
        texts = std::move(*answer);
        return series;
    });
    if (!found) {
        using Why = catalog::ArtFail::Why;
        for (const catalog::SeriesGame& g : queue->games) {  // błąd to nie „brak serii”
            if (!remember(db, g.id, now_ms)) {
                return db_retry();
            }
        }
        if (found.error().why == Why::rejected) {
            return {app::JobOutcome::fatal, "IGDB nie przyjmuje klucza z panelu"};
        }
        return {app::JobOutcome::retry,
                found.error().why == Why::limited ? "IGDB: za dużo zapytań" : "IGDB nie odpowiada"};
    }
    if (found->partial) {
        // Bez Wikidaty wynik byłby uboższy i już by został: te gry wracają po dobie.
        for (const catalog::SeriesGame& g : queue->games) {
            if (!remember(db, g.id, now_ms + kDay)) {
                return db_retry();
            }
        }
    } else if (!save(db, *queue, *found, texts, now_ms)) {
        return db_retry();
    }
    // Termin o chwilę później: inne czekające zadania wchodzą między paczki.
    return {app::JobOutcome::more, {}, 1};
}

}  // namespace es::srv::emu
