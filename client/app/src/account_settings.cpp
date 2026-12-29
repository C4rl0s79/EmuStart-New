#include "es/cli/app/account_settings.hpp"

#include "db_write.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

constexpr std::array<std::string_view, 15> kShared{
    "library.filters",       "achievements.hardcore", "deck.layout",         "library.hidden",
    "library.hidden_series", "library.series_order",  "library.hide",        "library.show",
    "library.sort",          "look.animations",       "look.series_desktop", "look.series_tv",
    "xenia.full_version",    "look.scroll_speed",     "library.series_saved"};

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, "ustawienia gracza: " + std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

ClientResult<std::map<std::string, std::string>> read(db::Database& db, db::Sql sql) {
    auto s = db.prepare(sql);
    if (!s) {
        return from_db(s.error());
    }
    std::map<std::string, std::string> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        if (std::string key = s->column_text(0); shared_setting(key)) {
            out.emplace(std::move(key), s->column_text(1));
        }
    }
}

ClientResult<void> write(db::Database& db, db::Sql sql, const std::string& key, const std::string* value) {
    if (auto r = detail::write_row(db, sql,
                                   [&](detail::Bind& b) {
                                       b.text(key);
                                       if (value != nullptr) {
                                           b.text(*value);
                                       }
                                   });
        !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> push(Session& session, db::Database& db, const std::string& key,
                        const std::string& value) {
    if (!api::valid_account_setting({key, value})) {
        return {};  // za duże na serwer: zostaje na tym komputerze
    }
    auto res = session.send(net::Request{http::verb::put, "/api/v1/me/settings",
                                         api::to_json(api::AccountSettings{{{key, value}}}), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() == 413) {
        return {};  // limit konta: jak wyżej, reszta ustawień idzie dalej
    }
    if (res->result_int() != 204) {
        return fail(ClientErrc::protocol, "zapis odrzucony (" + std::to_string(res->result_int()) + ")");
    }
    // Gracz mógł ją w czasie wysyłania zmienić (8-36): nowa wartość dalej czeka.
    return write(db,
                 db::Sql("DELETE FROM setting_pending WHERE key = ?1 AND EXISTS(SELECT 1 FROM settings s "
                         "WHERE s.key = ?1 AND s.value = ?2)"),
                 key, &value);
}

}  // namespace

bool shared_setting(std::string_view key) {
    return std::ranges::find(kShared, key) != kShared.end();
}

ClientResult<void> save_setting(db::Database& db, const std::string& key, const std::string& value) {
    auto tx = db.begin();
    if (!tx) {
        return from_db(tx.error());
    }
    if (auto r =
            write(db, db::Sql("INSERT OR REPLACE INTO settings(key, value) VALUES(?1, ?2)"), key, &value);
        !r) {
        return r;
    }
    if (shared_setting(key)) {
        if (auto r =
                write(db, db::Sql("INSERT OR IGNORE INTO setting_pending(key) VALUES(?1)"), key, nullptr);
            !r) {
            return r;
        }
    }
    if (auto c = tx->commit(); !c) {
        return from_db(c.error());
    }
    return {};
}

ClientResult<void> forget_account(db::Database& db) {
    for (const db::Sql sql : {db::Sql("DELETE FROM setting_pending"), db::Sql("DELETE FROM play_sessions")}) {
        if (auto r = db.execute(sql); !r) {
            return from_db(r.error());
        }
    }
    for (const std::string_view key : kShared) {
        if (auto r = write(db, db::Sql("DELETE FROM settings WHERE key = ?1"), std::string(key), nullptr);
            !r) {
            return r;
        }
    }
    return {};
}

ClientResult<bool> sync_settings(
    Session& session, db::Database& db,
    const std::function<bool(const std::string& key, const std::string& value)>& valid) {
    const auto pending = read(db, db::Sql("SELECT key, value FROM settings JOIN setting_pending USING(key)"));
    if (!pending) {
        return std::unexpected(pending.error());
    }
    for (const auto& [key, value] : *pending) {
        if (auto r = push(session, db, key, value); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    auto res = session.send(net::Request{http::verb::get, "/api/v1/me/settings", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    const auto remote = api::parse_account_settings(res->body());
    if (!remote) {
        return fail(ClientErrc::protocol, "odpowiedź spoza kontraktu");
    }
    auto local = read(db, db::Sql("SELECT key, value FROM settings"));
    if (!local) {
        return std::unexpected(std::move(local.error()));
    }
    bool changed = false;
    for (const api::AccountSetting& s : remote->items) {
        const auto mine = local->find(s.key);
        const bool same = mine != local->end() && mine->second == s.value;
        // Oczekująca, której serwer nie przyjął, wygrywa na tym komputerze.
        if (!same && shared_setting(s.key) && !pending->contains(s.key) && valid(s.key, s.value)) {
            if (auto r = write(db,
                               db::Sql("INSERT OR REPLACE INTO settings(key, value) SELECT ?1, ?2 WHERE NOT "
                                       "EXISTS(SELECT 1 FROM setting_pending WHERE key = ?1)"),
                               s.key, &s.value);
                !r) {
                return std::unexpected(std::move(r.error()));
            }
            changed = true;
        }
        local->erase(s.key);
    }
    for (const auto& [key, value] : *local) {
        if (pending->contains(key)) {
            continue;  // przed chwilą odrzucona
        }
        if (auto r = push(session, db, key, value); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    return changed;
}

}  // namespace es::cli::app
