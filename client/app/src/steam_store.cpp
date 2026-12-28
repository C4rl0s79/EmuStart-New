#include "es/cli/app/steam_store.hpp"

#include "db_write.hpp"

#include "es/api/description_html.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace json = boost::json;

namespace {

std::string text(const json::object& o, std::string_view key) {
    const auto* v = o.if_contains(key);
    const auto* s = v == nullptr ? nullptr : v->if_string();
    return s == nullptr ? std::string() : std::string(*s);
}

constexpr std::size_t kMaxNames = 16;  // tyle gatunków przyjmuje kontrakt

std::vector<std::string> names(const json::object& o, std::string_view key) {
    std::vector<std::string> out;
    const auto* v = o.if_contains(key);
    if (const auto* a = v == nullptr ? nullptr : v->if_array()) {
        for (const json::value& i : *a) {
            if (out.size() == kMaxNames) {
                break;
            }
            const auto* row = i.if_object();  // gatunki: {"id", "description"}
            std::string name = row != nullptr  ? text(*row, "description")
                               : i.is_string() ? std::string(i.get_string())
                                               : std::string();
            if (!name.empty() && !std::ranges::contains(out, name)) {
                out.push_back(std::move(name));
            }
        }
    }
    return out;
}

std::optional<std::string> joined(const std::vector<std::string>& all) {
    std::string out;
    for (const std::string& n : all) {
        out.append(out.empty() ? "" : ", ").append(n);
    }
    return out.empty() ? std::nullopt : std::optional(std::move(out));
}

std::optional<int> number(std::string_view s) {
    int n = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    return ec == std::errc() && end == s.data() + s.size() ? std::optional(n) : std::nullopt;
}

// Dane z sieci przechodzą przez ten sam parser co odpowiedź serwera.
std::optional<api::GameDetails> checked(const api::GameDetails& d) {
    auto r = api::parse_game_details(api::to_json(d));
    return r ? std::optional(std::move(*r)) : std::nullopt;
}

}  // namespace

std::optional<std::string> steam_date(std::string_view text) {
    const auto first = text.find(' ');
    const auto last = text.rfind(' ');
    if (first == std::string_view::npos || last == first) {
        return std::nullopt;
    }
    const auto day = number(text.substr(0, first));
    const auto year = number(text.substr(last + 1));
    const std::string_view word = text.substr(first + 1, last - first - 1);
    constexpr std::array<std::string_view, 12> kMonths{"sty", "lut", "mar", "kwi", "maj", "cze",
                                                       "lip", "sie", "wrz", "paź", "lis", "gru"};
    const auto month =
        std::ranges::find_if(kMonths, [&](std::string_view m) { return word.starts_with(m); }) -
        kMonths.begin();
    if (!day || !year || *day < 1 || *day > 31 || *year < 1950 || *year > 2100 || month == 12) {
        return std::nullopt;
    }
    return std::format("{:04}-{:02}-{:02}", *year, month + 1, *day);
}

std::expected<std::optional<api::GameDetails>, ArtFail> fetch_steam_details(const std::string& game_id,
                                                                            const std::string& title,
                                                                            const ArtSend& send) {
    const std::string app = game_id.substr(game_id.find(':') + 1);
    if (!api::valid_game_key(game_id) || !game_id.starts_with("steam:")) {
        return std::nullopt;
    }
    net::PublicRequest request;
    request.url = std::format("https://{}/api/appdetails?appids={}&l=polish", kSteamStoreHost, app);
    const auto res = send(request);
    if (const auto failed = art_failure(res)) {
        return std::unexpected(*failed);
    }
    boost::system::error_code ec;
    const json::value body = json::parse(res->body(), ec);
    const auto* all = ec ? nullptr : body.if_object();
    const auto* entry = all == nullptr ? nullptr : all->if_contains(app);
    const auto* row = entry == nullptr ? nullptr : entry->if_object();
    const auto* ok = row == nullptr ? nullptr : row->if_contains("success");
    if (ok == nullptr || !ok->is_bool()) {
        return std::unexpected(ArtFail{});  // przy limicie sklep odpowiada „null”
    }
    const auto* data_value = row->if_contains("data");
    const auto* data = data_value == nullptr ? nullptr : data_value->if_object();
    if (!ok->get_bool() || data == nullptr) {
        return std::nullopt;
    }
    api::GameDetails d;
    d.id = game_id;
    d.source = api::GameSource::steam;
    d.title = title;
    d.sort_title = title;
    api::GameDetails out = d;
    // Każda część osobno: jedno pole spoza kontraktu nie zabiera reszty.
    const auto add = [&](const auto& set) {
        api::GameDetails next = out;
        set(next);
        if (auto good = checked(next)) {
            out = std::move(*good);
        }
    };
    add([&](api::GameDetails& g) {
        api::GameDescription description;
        description.blocks = api::sanitize_description(text(*data, "about_the_game"));
        if (description.blocks.empty()) {  // bywa złożony z samych filmików
            description.blocks = api::sanitize_description(text(*data, "short_description"));
        }
        description.source = api::DescriptionSource::steam;
        description.lang = "pl";
        if (!description.blocks.empty()) {
            g.description = std::move(description);
        }
    });
    const auto meta = [](api::GameDetails& g) -> api::GameMeta& {
        return g.meta ? *g.meta : g.meta.emplace();
    };
    if (const auto studio = joined(names(*data, "developers"))) {
        add([&](api::GameDetails& g) { meta(g).developer = studio; });
    }
    if (const auto publisher = joined(names(*data, "publishers"))) {
        add([&](api::GameDetails& g) { meta(g).publisher = publisher; });
    }
    if (const auto genres = names(*data, "genres"); !genres.empty()) {
        add([&](api::GameDetails& g) { meta(g).genres = genres; });
    }
    const auto* release = data->if_contains("release_date");
    if (const auto* r = release == nullptr ? nullptr : release->if_object()) {
        if (const auto date = steam_date(text(*r, "date"))) {
            add([&](api::GameDetails& g) {
                meta(g).release_date = date;
                g.year = number(std::string_view(*date).substr(0, 4));
            });
        }
    }
    return out;
}

std::optional<SteamStoreEntry> steam_store_entry(db::Database& db, const std::string& game_id) {
    auto s = db.prepare("SELECT fetched_at, details_json FROM steam_store WHERE game_id = ?1");
    if (!s || !s->bind_text(1, game_id)) {
        return std::nullopt;
    }
    const auto row = s->step();
    if (!row || !*row) {
        return std::nullopt;
    }
    SteamStoreEntry out{s->column_int(0), std::nullopt};
    if (auto d = api::parse_game_details(s->column_text(1))) {
        out.details = std::move(*d);
    }
    return out;
}

std::optional<std::string> next_steam_store(db::Database& db, std::int64_t now) {
    auto s = db.prepare(
        "SELECT l.game_id FROM library l LEFT JOIN steam_store s ON s.game_id = l.game_id "
        "WHERE l.game_id LIKE 'steam:%' AND coalesce(s.fetched_at, 0) <= ?1 "
        "ORDER BY coalesce(s.fetched_at, 0), l.sort_title LIMIT 1");
    if (!s || !s->bind_int(1, now - kSteamStoreFresh) || !s->step().value_or(false)) {
        return std::nullopt;
    }
    return s->column_text(0);
}

bool save_steam_store(db::Database& db, const std::string& game_id, const SteamStoreEntry& entry) {
    auto tx = db.begin();
    if (!tx) {
        return false;
    }
    const std::int64_t year = entry.details && entry.details->year ? *entry.details->year : 0;
    if (auto r = detail::write_row(
            db,
            db::Sql("INSERT OR REPLACE INTO steam_store(game_id, fetched_at, year, details_json) "
                    "VALUES(?1, ?2, nullif(?3, 0), ?4)"),
            [&](detail::Bind& b) {
                b.text(game_id)
                    .num(entry.fetched_at)
                    .num(year)
                    .text(entry.details ? api::to_json(*entry.details) : std::string());
            });
        !r) {
        return false;
    }
    if (auto r = detail::write_row(db, db::Sql("UPDATE library SET year = nullif(?2, 0) WHERE game_id = ?1"),
                                   [&](detail::Bind& b) { b.text(game_id).num(year); });
        !r) {
        return false;
    }
    return tx->commit().has_value();
}

}  // namespace es::cli::app
