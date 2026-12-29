#include "es/cli/app/collections.hpp"

#include "db_write.hpp"

#include <boost/beast/http/verb.hpp>

#include <charconv>
#include <optional>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, "kolekcje: " + std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

ClientResult<std::vector<api::CollectionEntry>> read(db::Database& db, db::Sql sql) {
    auto s = db.prepare(sql);
    if (!s) {
        return from_db(s.error());
    }
    std::vector<api::CollectionEntry> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_text(0), s->column_text(1), s->column_int(2) != 0});
    }
}

ClientResult<void> push(Session& session, db::Database& db) {
    for (;;) {
        auto items =
            read(db, db::Sql("SELECT name, game, member FROM collections WHERE pending = 1 LIMIT 100"));
        if (!items) {
            return std::unexpected(std::move(items.error()));
        }
        if (items->empty()) {
            return {};
        }
        auto res = session.send(net::Request{http::verb::put, "/api/v1/me/collections",
                                             api::to_json(api::CollectionReport{*items}), std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 204) {
            return fail(ClientErrc::protocol, "zapis odrzucony (" + std::to_string(res->result_int()) + ")");
        }
        for (const api::CollectionEntry& e : *items) {
            if (auto r = detail::write_row(
                    db,
                    db::Sql("UPDATE collections SET pending = 0 WHERE name = ?1 AND game = ?2 AND "
                            "member = ?3"),  // gracz mógł ją w tym czasie zmienić (8-36)
                    [&](detail::Bind& b) { b.text(e.name).text(e.game).num(e.member ? 1 : 0); });
                !r) {
                return from_db(r.error());
            }
        }
    }
}

}  // namespace

ClientResult<std::vector<api::CollectionEntry>> load_collections(db::Database& db) {
    return read(db, db::Sql("SELECT DISTINCT c.name, COALESCE(r.main_id, c.game), 1 FROM collections c "
                            "LEFT JOIN releases r ON r.game_id = c.game WHERE c.member = 1"));
}

ClientResult<void> set_collection(db::Database& db, const api::CollectionEntry& entry) {
    if (!api::valid_collection_name(entry.name)) {
        return fail(ClientErrc::storage, "niedozwolona nazwa");
    }
    if (entry.member) {
        // Serwer pomija wpisy ponad limit bez błędu, więc gracz dowiaduje się tutaj.
        const auto all = load_collections(db);
        if (!all) {
            return std::unexpected(all.error());
        }
        std::set<std::string> names{entry.name};
        for (const api::CollectionEntry& e : *all) {
            names.insert(e.name);
        }
        if (names.size() > 500 || all->size() >= 100'000) {
            return fail(ClientErrc::storage, "limit 500 kolekcji i 100 000 wpisów");
        }
    }
    if (auto r = detail::write_row(
            db,
            db::Sql("INSERT OR REPLACE INTO collections(name, game, member, pending) VALUES(?1, ?2, ?3, 1)"),
            [&](detail::Bind& b) { b.text(entry.name).text(entry.game).num(entry.member ? 1 : 0); });
        !r) {
        return from_db(r.error());
    }
    if (!entry.member) {
        // Gra mogła trafić do kolekcji pod kluczem dołączonego dziś wydania.
        if (auto r = detail::write_row(
                db,
                db::Sql("UPDATE collections SET member = 0, pending = 1 WHERE name = ?1 AND member = 1 AND "
                        "game IN (SELECT game_id FROM releases WHERE main_id = ?2)"),
                [&](detail::Bind& b) { b.text(entry.name).text(entry.game); });
            !r) {
            return from_db(r.error());
        }
    }
    return {};
}

ClientResult<bool> sync_collections(Session& session, db::Database& db) {
    if (auto r = push(session, db); !r) {
        return std::unexpected(std::move(r.error()));
    }
    bool changed = false;
    for (int n = 0; n < 1000; ++n) {  // zepsuty serwer: `more` bez końca
        auto rev = db.query_text("SELECT value FROM meta WHERE key = 'collections_rev'");
        if (!rev) {
            return from_db(rev.error());
        }
        const std::string since = rev->value_or("0");
        auto res = session.send(
            net::Request{http::verb::get, "/api/v1/me/collections?since=" + since, {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200) {
            return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
        }
        const auto page = api::parse_collection_page(res->body());
        std::int64_t from = 0;
        std::from_chars(since.data(), since.data() + since.size(), from);
        if (!page || (page->more && page->rev <= from)) {
            return fail(ClientErrc::protocol, "odpowiedź spoza kontraktu");  // `more` bez postępu = pętla
        }
        auto tx = db.begin();
        if (!tx) {
            return from_db(tx.error());
        }
        const auto full = detail::take_full(db, "collections");
        if (!full) {
            return from_db(full.error());
        }
        if (*full) {  // od zera: serwer ma całość, zostają tylko zmiany jeszcze niewysłane
            if (auto r = db.execute("DELETE FROM collections WHERE pending = 0"); !r) {
                return from_db(r.error());
            }
        }
        for (const api::CollectionEntry& e : page->items) {
            if (auto r = detail::write_row(
                    db,
                    db::Sql(
                        "INSERT INTO collections(name, game, member) VALUES(?1, ?2, ?3) ON CONFLICT(name, "
                        "game) DO UPDATE SET member = excluded.member WHERE pending = 0"),
                    [&](detail::Bind& b) { b.text(e.name).text(e.game).num(e.member ? 1 : 0); });
                !r) {
                return from_db(r.error());
            }
        }
        if (auto r = detail::write_row(
                db, db::Sql("INSERT OR REPLACE INTO meta(key, value) VALUES('collections_rev', ?1)"),
                [&](detail::Bind& b) { b.text(std::to_string(page->rev)); });
            !r) {
            return from_db(r.error());
        }
        if (auto c = tx->commit(); !c) {
            return from_db(c.error());
        }
        changed = changed || !page->items.empty();
        if (!page->more) {
            return changed;
        }
    }
    return fail(ClientErrc::protocol, "za dużo stron");
}

}  // namespace es::cli::app
