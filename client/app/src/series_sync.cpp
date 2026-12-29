#include "es/cli/app/series_sync.hpp"

#include "db_write.hpp"

#include "es/api/dto.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <charconv>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;
namespace json = boost::json;

constexpr std::int64_t kDay = 24LL * 3600 * 1000;
constexpr std::int64_t kSearchAgain = 30 * kDay;  // „brak serii” wygasa: serwisom przybywa danych

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, "serie gier: " + std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

std::string to_text(const std::vector<std::string>& names) {
    return json::serialize(json::value_from(names));
}

std::vector<std::string> from_text(const std::string& text) {
    std::vector<std::string> out;
    boost::system::error_code ec;
    const json::value v = json::parse(text, ec);
    if (const auto* a = ec ? nullptr : v.if_array()) {
        for (const json::value& i : *a) {
            if (i.is_string()) {
                out.emplace_back(i.get_string());
            }
        }
    }
    return out;
}

// Zmieniony wpis czeka na wysłanie. `keep` = istniejącego nie ruszać, poza samą datą gry Steam z serwera.
db::DbResult<void> store(db::Database& db, const api::GameSeries& e, bool keep) {
    return detail::write_row(
        db,
        db::Sql(
            "INSERT INTO series(target, manual, series, grps, released, pending) "
            "VALUES(?1, 0, ?2, ?3, ?4, 1) ON CONFLICT(target, manual) DO UPDATE SET series = "
            "excluded.series, grps = excluded.grps, released = CASE WHEN ?5 = 1 AND excluded.released = 0 "
            "THEN "
            "released ELSE excluded.released END, pending = 1 WHERE (?5 = 0 OR (target LIKE 'steam:%' AND "
            "series = '[]' AND grps = '[]')) AND (series IS NOT excluded.series OR grps <> excluded.grps OR "
            "released <> excluded.released)"),
        [&](detail::Bind& b) {
            b.text(e.target).text(to_text(*e.series)).text(to_text(e.groups)).num(e.order).num(keep ? 1 : 0);
        });
}

}  // namespace

ClientResult<std::vector<api::GameSeries>> load_series(db::Database& db) {
    auto s = db.prepare(
        "SELECT target, series, grps, released, manual FROM series s WHERE series IS NOT NULL AND (manual = "
        "1 "
        "OR NOT EXISTS(SELECT 1 FROM series m WHERE m.target = s.target AND m.manual = 1 AND m.series IS NOT "
        "NULL))");
    if (!s) {
        return from_db(s.error());
    }
    std::vector<api::GameSeries> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_text(0), from_text(s->column_text(1)), from_text(s->column_text(2)),
                       s->column_int(3), s->column_int(4) != 0});
    }
}

ClientResult<void> set_series(db::Database& db, const std::string& game,
                              const std::optional<std::vector<std::string>>& series) {
    if (auto r = detail::write_row(
            db,
            db::Sql(
                "INSERT OR REPLACE INTO series(target, manual, series, grps, released, pending) VALUES(?1, "
                "1, nullif(?2, ''), '[]', coalesce((SELECT released FROM series WHERE target = ?1 AND "
                "manual = 0), 0), 1)"),
            [&](detail::Bind& b) { b.text(game).text(series ? to_text(*series) : ""); });
        !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> SeriesSync::pull() {
    for (int n = 0; n < 1000; ++n) {  // zepsuty serwer: `more` bez końca
        auto rev = db_->query_text("SELECT value FROM meta WHERE key = 'series_rev'");
        if (!rev) {
            return from_db(rev.error());
        }
        const std::string since = rev->value_or("0");
        auto res = session_->send(
            net::Request{http::verb::get, "/api/v1/me/series?since=" + since, {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200) {
            return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
        }
        const auto page = api::parse_game_series_page(res->body());
        std::int64_t from = 0;
        std::from_chars(since.data(), since.data() + since.size(), from);
        if (!page || (page->more && page->rev <= from)) {
            return fail(ClientErrc::protocol, "odpowiedź spoza kontraktu");  // `more` bez postępu = pętla
        }
        auto tx = db_->begin();
        if (!tx) {
            return from_db(tx.error());
        }
        const auto full = detail::take_full(*db_, "series");
        if (!full) {
            return from_db(full.error());
        }
        if (*full) {  // od zera: serwer ma całość poza grami Steam, które rozpoznaje tylko klient
            for (const db::Sql sql :
                 {db::Sql(
                      "DELETE FROM series WHERE pending = 0 AND (manual <> 0 OR target NOT LIKE 'steam:%')"),
                  db::Sql("DELETE FROM series_search WHERE game NOT LIKE 'steam:%'")}) {
                if (auto r = db_->execute(sql); !r) {
                    return from_db(r.error());
                }
            }
        }
        for (const api::GameSeries& e : page->items) {
            auto r = detail::write_row(
                *db_,
                db::Sql("INSERT INTO series(target, manual, series, grps, released) "
                        "VALUES(?1, ?2, nullif(?3, ''), ?4, ?5) ON CONFLICT(target, manual) DO UPDATE SET "
                        "series = excluded.series, grps = excluded.grps, released = excluded.released WHERE "
                        "pending = 0"),
                [&](detail::Bind& b) {
                    b.text(e.target).num(e.manual ? 1 : 0).text(e.series ? to_text(*e.series) : "");
                    b.text(to_text(e.groups)).num(e.order);
                });
            // Grę rozpoznał już inny komputer.
            if (r && !e.manual && e.series && !e.target.starts_with(api::kSeriesTarget)) {
                const std::int64_t again = e.series->empty() && e.groups.empty() ? now_() + kSearchAgain : 0;
                r = detail::write_row(
                    *db_,
                    db::Sql("INSERT OR IGNORE INTO series_search(game, retry_at) VALUES(?1, nullif(?2, 0))"),
                    [&](detail::Bind& b) { b.text(e.target).num(again); });
            }
            if (!r) {
                return from_db(r.error());
            }
        }
        if (auto r = detail::write_row(
                *db_, db::Sql("INSERT OR REPLACE INTO meta(key, value) VALUES('series_rev', ?1)"),
                [&](detail::Bind& b) { b.text(std::to_string(page->rev)); });
            !r) {
            return from_db(r.error());
        }
        if (auto c = tx->commit(); !c) {
            return from_db(c.error());
        }
        if (!page->more) {
            return {};
        }
    }
    return fail(ClientErrc::protocol, "za dużo stron");
}

ClientResult<void> SeriesSync::push() {
    for (;;) {
        api::GameSeriesReport report;
        std::vector<std::string> sent;  // seria jak w bazie: gracz mógł ją w czasie wysyłania zmienić (8-36)
        {
            auto s = db_->prepare(
                "SELECT target, manual, series, grps, released FROM series WHERE pending = 1 LIMIT 100");
            if (!s) {
                return from_db(s.error());
            }
            for (;;) {
                auto row = s->step();
                if (!row) {
                    return from_db(row.error());
                }
                if (!*row) {
                    break;
                }
                sent.push_back(s->column_is_null(2) ? std::string() : s->column_text(2));
                report.items.push_back(
                    {s->column_text(0),
                     s->column_is_null(2) ? std::nullopt : std::optional(from_text(s->column_text(2))),
                     from_text(s->column_text(3)), s->column_int(4), s->column_int(1) != 0});
            }
        }
        if (report.items.empty()) {
            return {};
        }
        auto res = session_->send(
            net::Request{http::verb::put, "/api/v1/me/series", api::to_json(report), std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 204) {
            return fail(ClientErrc::protocol, "zapis odrzucony (" + std::to_string(res->result_int()) + ")");
        }
        for (std::size_t i = 0; i < sent.size(); ++i) {
            const api::GameSeries& e = report.items[i];
            if (auto r = detail::write_row(
                    *db_,
                    db::Sql("UPDATE series SET pending = 0 WHERE target = ?1 AND manual = ?2 AND series IS "
                            "nullif(?3, '')"),
                    [&](detail::Bind& b) { b.text(e.target).num(e.manual ? 1 : 0).text(sent[i]); });
                !r) {
                return from_db(r.error());
            }
        }
    }
}

// Gry ze Steama zna tylko klient: serwer rozpoznaje je w IGDB swoim kluczem (8-58).
ClientResult<void> SeriesSync::lookup() {
    waiting_ = false;
    std::vector<api::SeriesLookup::Game> games;
    auto s = db_->prepare("SELECT game_id, title FROM library WHERE game_id LIKE 'steam:%' ORDER BY game_id");
    if (!s) {
        return from_db(s.error());
    }
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            break;
        }
        if (std::string title = api::clean_text(s->column_text(1)); !title.empty()) {
            games.push_back({s->column_text(0), std::move(title)});
        }
    }
    for (std::size_t at = 0; at < games.size(); at += api::kMaxSeriesReport) {
        const auto from = games.begin() + static_cast<std::ptrdiff_t>(at);
        const api::SeriesLookup ask{
            {from, from + static_cast<std::ptrdiff_t>(std::min(api::kMaxSeriesReport, games.size() - at))}};
        auto res = session_->send(
            net::Request{http::verb::post, "/api/v1/me/series/lookup", api::to_json(ask), std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        const auto page = api::parse_game_series_page(res->result_int() == 200 ? res->body() : "");
        if (!page) {
            continue;  // dodatek: odrzucony tytuł nie może zatrzymać reszty rozpoznawania
        }
        waiting_ = waiting_ || page->more;
        for (const api::GameSeries& e : page->items) {
            const bool none = !e.series || (e.series->empty() && e.groups.empty());
            // Pusta lista ani brak daty nie kasują tego, co klient już wie.
            auto r = detail::write_row(
                *db_,
                db::Sql(
                    "INSERT INTO series(target, manual, series, grps, released) VALUES(?1, 0, ?2, ?3, ?4) "
                    "ON CONFLICT(target, manual) DO UPDATE SET series = CASE WHEN excluded.series = '[]' "
                    "THEN series ELSE excluded.series END, grps = CASE WHEN excluded.grps = '[]' THEN grps "
                    "ELSE excluded.grps END, released = CASE WHEN excluded.released = 0 THEN released ELSE "
                    "excluded.released END"),
                [&](detail::Bind& b) {
                    b.text(e.target).text(to_text(e.series.value_or(std::vector<std::string>{})));
                    b.text(to_text(e.groups)).num(e.order);
                });
            if (r && !none) {
                r = detail::write_row(
                    *db_, db::Sql("INSERT OR REPLACE INTO series_search(game, retry_at) VALUES(?1, NULL)"),
                    [&](detail::Bind& b) { b.text(e.target); });
            }
            if (!r) {
                return from_db(r.error());
            }
        }
    }
    return {};
}

ClientResult<void> SeriesSync::forget_answers(db::Database& db) {
    for (const db::Sql sql : {db::Sql("DELETE FROM series_search WHERE game LIKE 'steam:%'"),
                              db::Sql("DELETE FROM meta WHERE key = 'series_rev'")}) {
        if (auto r = db.execute(sql); !r) {
            return from_db(r.error());
        }
    }
    return {};
}

ClientResult<bool> SeriesSync::begin() {
    queue_.clear();
    parents_.clear();
    at_ = ready_ = failures_ = 0;
    if (auto r = push(); !r) {  // wyniki sprzed przerwania
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = pull(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = lookup(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    auto known = db_->prepare(
        "SELECT target, series FROM series WHERE manual = 0 AND series IS NOT NULL AND target >= 'series:' "
        "AND target < 'series;'");
    if (!known) {
        return from_db(known.error());
    }
    for (;;) {
        auto row = known->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            break;
        }
        for (const std::string& p : from_text(known->column_text(1))) {
            add_parent(parents_, known->column_text(0).substr(api::kSeriesTarget.size()), p);
        }
    }
    std::map<std::string, std::vector<std::string>> others;
    auto releases = db_->prepare("SELECT DISTINCT main_id, title FROM releases ORDER BY main_id, title");
    if (!releases) {
        return from_db(releases.error());
    }
    for (;;) {
        auto row = releases->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            break;
        }
        others[releases->column_text(0)].push_back(releases->column_text(1));
    }
    // Ujemne terminy są z wersji, w których klient miał własny klucz IGDB.
    auto s = db_->prepare(
        "SELECT l.game_id, l.title, coalesce(l.system_id, ''), s.game IS NULL OR abs(s.retry_at) <= ?1 "
        "FROM library l LEFT JOIN series_search s ON s.game = l.game_id WHERE l.game_id LIKE 'steam:%' "
        "ORDER BY abs(coalesce(s.retry_at, 0)), l.sort_title");
    if (!s) {
        return from_db(s.error());
    }
    if (auto b = s->bind_int(1, now_()); !b) {
        return from_db(b.error());
    }
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return !queue_.empty();
        }
        if (s->column_int(3) == 0) {
            ++ready_;
            continue;
        }
        const auto known_titles = others.find(s->column_text(0));
        queue_.push_back({s->column_text(0), s->column_text(1), s->column_text(2),
                          known_titles == others.end() ? std::vector<std::string>{} : known_titles->second});
    }
}

std::vector<SeriesGame> SeriesSync::batch() const {
    const auto from = queue_.begin() + static_cast<std::ptrdiff_t>(at_);
    return {from, from + static_cast<std::ptrdiff_t>(std::min(kBatch, queue_.size() - at_))};
}

bool SeriesSync::skip() {
    // Na koniec kolejki następnego przebiegu: paczka, która zawsze się nie udaje, nie zatrzymuje reszty.
    for (const SeriesGame& g : batch()) {
        if (!detail::write_row(*db_,
                               db::Sql("INSERT OR REPLACE INTO series_search(game, retry_at) VALUES(?1, ?2)"),
                               [&](detail::Bind& b) { b.text(g.id).num(now_()); })) {
            return false;
        }
    }
    at_ += std::min(kBatch, queue_.size() - at_);
    return ++failures_ < 3;
}

ClientResult<void> SeriesSync::save(const SeriesFound& found) {
    failures_ = 0;
    auto tx = db_->begin();
    if (!tx) {
        return from_db(tx.error());
    }
    for (const SeriesInfo& g : found.games) {
        // Sama Wikidata nie zmienia znanego wyniku, a pusty nic nie mówi: inni nie mogą dostać „brak serii”.
        db::DbResult<void> r;
        if (!g.series.empty() || !g.groups.empty()) {
            r = store(*db_, series_entry(g), true);
        }
        if (r) {
            const std::int64_t again = now_() + (found.partial ? kDay : kSearchAgain);
            r = detail::write_row(
                *db_, db::Sql("INSERT OR REPLACE INTO series_search(game, retry_at) VALUES(?1, ?2)"),
                [&](detail::Bind& b) { b.text(g.id).num(again); });
        }
        if (!r) {
            return from_db(r.error());
        }
    }
    for (const api::GameSeries& e : parent_entries(found.parents, parents_)) {
        if (auto r = store(*db_, e, false); !r) {
            return from_db(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return from_db(c.error());
    }
    at_ += std::min(found.games.size(), queue_.size() - at_);
    std::ignore = push();  // zajęty serwer nie przerywa rozpoznawania: wyniki idą z następną paczką
    return {};
}

}  // namespace es::cli::app
