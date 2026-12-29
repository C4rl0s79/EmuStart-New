#include "es/srv/emu/igdb_sync.hpp"

#include "es/srv/app/db_lock.hpp"
#include "es/srv/domain/description.hpp"
#include "es/srv/emu/description_match.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <tuple>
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
// 6 razy szybsze niż `NOT EXISTS`). `plain` = bez okładki sklepu i wspólnej grafiki od dostawcy; te, których
// bez klucza gracza nie widać, się nie liczą. `due` = brakuje serii, opisu albo okładki, a gra jest nowa albo
// minął jej termin. `bald` = gra bez tła sklepu i bez wspólnego tła od jakiegokolwiek dostawcy. ?2 = serwer
// pobiera grafiki.
#define ES_IGDB_GAMES                                                                                        \
    "WITH g AS (SELECT id, coalesce((SELECT m.title FROM description_match m WHERE m.game_id = x.id), "      \
    "title) "                                                                                                \
    "AS title, coalesce(system_id, '') AS system, source, (SELECT x.source || ':' || "                       \
    "e.ext_id FROM game_ext_ids e WHERE e.game_id = x.id AND e.source = x.source) AS key, x.id NOT IN ("     \
    "SELECT game_id FROM descriptions WHERE blocks_json <> '[]') AS bare, ?2 AND x.source = 'emu' AND x.id " \
    "NOT IN (SELECT "                                                                                        \
    "game_id FROM game_media WHERE kind = 'cover' AND is_default = 1) AS plain, ?2 AND x.source IN "         \
    "('emu', 'gog') AND x.id NOT IN (SELECT game_id FROM game_media WHERE kind = 'background' AND "          \
    "is_default = 1) AS bald FROM games x "                                                                  \
    "WHERE deleted = 0 AND main_id IS NULL AND coalesce(system_id, '') <> 'amigawhddemos' "                  \
    "UNION ALL SELECT 0, title, '', 'steam', game, 0, 0, 0 FROM igdb_titles), "                              \
    "p AS (SELECT id, title, system, source, key, bare, plain AND key NOT IN (SELECT target FROM "           \
    "art_choice WHERE user_id = 0 AND kind = 'cover' AND animated = 0 AND provider NOT IN ('iidb', "         \
    "'steamgriddb', 'thegamesdb')) AS plain, bald AND key NOT IN (SELECT target FROM art_choice WHERE "      \
    "user_id = 0 AND kind = 'hero' AND animated = 0) AS bald "                                               \
    "FROM g WHERE key IS NOT NULL), "                                                                        \
    "q AS (SELECT p.*, s.retry_at, (s.game IS NULL OR coalesce(s.retry_at <= ?1, 0)) AND "                   \
    "(bare OR plain OR bald "                                                                                \
    "OR NOT EXISTS(SELECT 1 FROM game_series r WHERE r.target = p.key AND r.user_id = 0 AND (r.series <> "   \
    "'[]' "                                                                                                  \
    "OR r.grps <> '[]'))) AS due FROM p LEFT JOIN igdb_search s ON s.game = p.key) "
// NOLINTEND(cppcoreguidelines-macro-usage)

struct Queue {
    std::vector<catalog::SeriesGame> games;
    std::map<std::string, std::int64_t> bare;   // klucz → numer gry bez opisu
    std::map<std::string, std::int64_t> plain;  // klucz → numer gry bez okładki
    std::map<std::string, std::int64_t> bald;   // klucz → numer gry bez tła
    std::int64_t due = 0;
    std::int64_t total = 0;
};

db::DbResult<Queue> next_games(db::Database& db, std::int64_t now_ms, bool covers) {
    Queue out;
    std::vector<std::int64_t> ids;
    auto count = db.prepare(ES_IGDB_GAMES "SELECT count(*), coalesce(sum(due), 0) FROM q");
    ES_TRY(count);
    ES_TRY(count->bind_int(1, now_ms));
    ES_TRY(count->bind_int(2, covers ? 1 : 0));
    ES_TRY(count->step());
    out.total = count->column_int(0);
    out.due = count->column_int(1);
    if (out.due == 0) {
        return out;
    }
    // Najpierw nowe: na przemian Steam (gracz właśnie pyta) i biblioteka, z niej GOG; paczka, która się nie
    // udała, wraca na koniec.
    auto s = db.prepare(
        ES_IGDB_GAMES
        "SELECT id, key, title, system, bare, plain, bald FROM q WHERE due ORDER BY coalesce(retry_at, 0), "
        "row_number() OVER (PARTITION BY coalesce(retry_at, 0), source = 'steam' ORDER BY "
        "source = 'emu', id, key), source <> 'steam' LIMIT 40");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, now_ms));
    ES_TRY(s->bind_int(2, covers ? 1 : 0));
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
        if (s->column_int(5) != 0) {
            out.plain.emplace(s->column_text(1), ids.back());
        }
        if (s->column_int(6) != 0) {
            out.bald.emplace(s->column_text(1), ids.back());
        }
    }
    std::size_t titles = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto other = db.prepare(
            "SELECT DISTINCT title FROM games WHERE main_id = ?1 AND deleted = 0 AND ?1 NOT IN (SELECT "
            "game_id "
            "FROM description_match) ORDER BY title");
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

struct Found {
    std::map<std::string, catalog::IgdbExtras> extras;                          // `slug` → opis i okładka
    std::map<std::string, imgdec::MediaResult<imgdec::ReencodedImage>> covers;  // adres → plik
};

// Opis albo okładka edycji, a gdy ich nie ma, gry bazowej.
std::string extra_of(const catalog::SeriesInfo& g, const Found& found,
                     std::string catalog::IgdbExtras::* field) {
    for (const std::string& slug : {g.slug, g.base_slug}) {
        if (const auto it = found.extras.find(slug);
            it != found.extras.end() && !(it->second.*field).empty()) {
            return it->second.*field;
        }
    }
    return {};
}

// Pliki grafik paczki, bez blokady bazy. Po trzech brakach odpowiedzi z rzędu reszta czeka: zadania idą po
// kolei, a jeden zepsuty plik nie zatrzymuje pozostałych.
void fetch_covers(const Queue& queue, const catalog::SeriesFound& series, const IgdbCovers& covers,
                  Found& found) {
    int failed = 0;
    for (const catalog::SeriesInfo& g : series.games) {
        for (const std::string& url :
             {queue.plain.contains(g.id) ? extra_of(g, found, &catalog::IgdbExtras::cover) : std::string(),
              queue.bald.contains(g.id) ? extra_of(g, found, &catalog::IgdbExtras::hero) : std::string()}) {
            if (url.empty() || found.covers.contains(url)) {
                continue;
            }
            const auto& file = found.covers.emplace(url, covers.fetch(url)).first->second;
            const bool outage = !file && file.error().code != imgdec::MediaErrc::invalid;
            failed = outage ? failed + 1 : 0;
            if (failed == 3) {
                return;
            }
        }
    }
}

// Termin następnego pytania o grafikę gry: 0 = jest.
imgdec::MediaResult<std::int64_t> save_picture(api::MediaKind kind, const std::string& url, std::int64_t game,
                                               const Found& found, infra::MediaStore& store,
                                               std::int64_t now_ms) {
    if (url.empty()) {
        return now_ms + kSearchAgain;
    }
    const auto file = found.covers.find(url);
    if (file == found.covers.end() || !file->second) {
        const bool broken =
            file != found.covers.end() && file->second.error().code == imgdec::MediaErrc::invalid;
        return now_ms + (broken ? kSearchAgain : kDay);
    }
    const auto media = store.add(*file->second);
    ES_TRY(media);
    ES_TRY(store.link(game, kind, *media, api::MediaSource::igdb, true));
    return 0;
}

db::DbResult<void> save(db::Database& db, const Queue& queue, const catalog::SeriesFound& found,
                        const Found& extras, const IgdbCovers& covers, std::int64_t now_ms) {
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
    std::map<std::string, std::int64_t> cover_again;
    for (const catalog::SeriesInfo& g : found.games) {
        for (const auto& [games, kind, field] :
             {std::tuple{&queue.plain, api::MediaKind::cover, &catalog::IgdbExtras::cover},
              std::tuple{&queue.bald, api::MediaKind::background, &catalog::IgdbExtras::hero}}) {
            const auto game = games->find(g.id);
            if (game == games->end()) {
                continue;
            }
            // Pełny dysk nie zatrzymuje serii i opisów.
            const std::int64_t again =
                save_picture(kind, extra_of(g, extras, field), game->second, extras, *covers.store, now_ms)
                    .value_or(now_ms + kDay);
            std::int64_t& at = cover_again[g.id];
            at = at == 0 || again == 0 ? std::max(at, again) : std::min(at, again);
        }
    }
    auto tx = db.begin();
    ES_TRY(tx);
    for (const catalog::SeriesInfo& g : found.games) {
        bool none = g.series.empty() && g.groups.empty();
        if (const auto game = queue.bare.find(g.id); game != queue.bare.end()) {
            const std::string text = extra_of(g, extras, &catalog::IgdbExtras::text);
            const auto blocks = text.empty() ? std::vector<api::DescriptionBlock>{}
                                             : domain::sanitize_description(domain::text_as_html(text));
            if (blocks.empty()) {
                none = true;  // opis może się w IGDB pojawić
            } else {
                infra::DescriptionRow row;
                row.source = api::DescriptionSource::igdb;
                row.lang = "en";
                row.text_raw = text;
                row.blocks_json = api::to_json(blocks);
                row.fetched_at = now_ms;
                row.checked_at = now_ms;
                ES_TRY(infra::GameStore(db).save_description(game->second, row));
            }
        }
        std::int64_t again = none ? now_ms + kSearchAgain : 0;
        if (const auto cover = cover_again.find(g.id); cover != cover_again.end() && cover->second != 0) {
            again = again == 0 ? cover->second : std::min(again, cover->second);
        }
        ES_TRY(remember(db, g.id, again));
    }
    return tx->commit();
}

}  // namespace

app::JobStep igdb_step(app::JobContext& c, db::Database& db, const catalog::IgdbQuery& query,
                       const catalog::ArtSend& send, std::int64_t now_ms, const IgdbCovers& covers) {
    const auto started = std::chrono::steady_clock::now();
    if (!query) {
        return {};
    }
    const auto db_retry = [] { return app::JobStep{app::JobOutcome::retry, "dane z IGDB: baza"}; };
    const auto queue = next_games(db, now_ms, covers.store != nullptr && covers.fetch);
    if (!queue || !c.set_progress(queue->total - queue->due, queue->total)) {
        return db_retry();
    }
    if (queue->games.empty()) {
        return {};
    }
    const auto rev = description_match_rev(db);
    if (!rev) {
        return db_retry();
    }
    Found extras;
    const auto found = app::DbLock::unlocked([&]() -> catalog::SeriesResult {
        auto series = catalog::recognise_series(query, send, queue->games);
        if (!series || series->partial) {
            return series;
        }
        std::vector<std::string> slugs;
        for (const catalog::SeriesInfo& g : series->games) {
            if (queue->bare.contains(g.id) || queue->plain.contains(g.id) || queue->bald.contains(g.id)) {
                slugs.push_back(g.slug);
                slugs.push_back(g.base_slug);
            }
        }
        auto answer = catalog::igdb_extras(query, slugs);
        if (!answer) {
            return std::unexpected(answer.error());
        }
        extras.extras = std::move(*answer);
        fetch_covers(*queue, *series, covers, extras);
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
        if (found.error().why == Why::limited) {
            // Prośba o przerwę to nie nieudana próba. Termin liczy się od początku kroku, stąd dodany jego
            // czas.
            std::cerr << "es-server: IGDB: za duzo zapytan, minuta przerwy\n";
            const auto spent = std::chrono::steady_clock::now() - started;
            return {app::JobOutcome::more,
                    {},
                    60'000 + std::chrono::duration_cast<std::chrono::milliseconds>(spent).count()};
        }
        return {app::JobOutcome::retry, "IGDB nie odpowiada"};
    }
    const auto rev_now = description_match_rev(db);
    if (!rev_now) {
        return db_retry();
    }
    if (*rev_now != *rev) {
        return {app::JobOutcome::more, {}, 1};  // poprawka administratora w trakcie: pytaj pod nową nazwą
    }
    if (found->partial) {
        // Bez Wikidaty wynik byłby uboższy i już by został: te gry wracają po dobie.
        for (const catalog::SeriesGame& g : queue->games) {
            if (!remember(db, g.id, now_ms + kDay)) {
                return db_retry();
            }
        }
    } else if (!save(db, *queue, *found, extras, covers, now_ms)) {
        return db_retry();
    }
    // Termin o chwilę później: inne czekające zadania wchodzą między paczki.
    return {app::JobOutcome::more, {}, 1};
}

}  // namespace es::srv::emu
