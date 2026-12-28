#include "es/srv/emu/launchbox.hpp"

#include "xml_elements.hpp"

#include "es/common/utf8.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/domain/description.hpp"
#include "es/srv/emu/description_match.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <boost/beast/http/field.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#define ES_TRY(expr)                                  \
    do {                                              \
        if (auto&& es_try_r = (expr); !es_try_r) {    \
            return std::unexpected(es_try_r.error()); \
        }                                             \
    } while (false)
// NOLINTEND(cppcoreguidelines-macro-usage)

namespace es::srv::emu {

namespace fs = std::filesystem;
namespace bhttp = boost::beast::http;

namespace {

constexpr int kImportRev = 4;  // podnieś, gdy zmieni się dopasowanie albo zapisywane pola
constexpr std::string_view kEtagKey = "launchbox.etag";
constexpr std::string_view kCheckedKey = "launchbox.checked_at";
constexpr std::string_view kDoneKey = "launchbox.done";
constexpr std::string_view kDownload = "download";  // punkt kontrolny: „<rozmiar> <etag>”
constexpr std::int64_t kRefreshMs = std::int64_t{7} * 24 * 3600 * 1000;
constexpr std::uint64_t kPiece = std::uint64_t{8} << 20U;
constexpr std::uint64_t kMaxZip = std::uint64_t{1} << 30U;
constexpr std::size_t kBatch = 500;
constexpr std::size_t kMaxOverview = std::size_t{64} << 10U;
constexpr std::size_t kMaxKnown = 1'000'000;  // prawdziwa baza ma ok. 200 tys. gier
constexpr int kBrokenZipAttempt = 3;          // dopiero ta próba uznaje paczkę za uszkodzoną

std::unexpected<std::string> db_fail() {
    return std::unexpected(std::string("opisy LaunchBox: baza"));
}

template <class T>
std::optional<T> number(std::string_view s) {
    T v{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return ec == std::errc{} && end == s.data() + s.size() ? std::optional(v) : std::nullopt;
}

// Pole do pokazania: jedna linia, w limicie kontraktu; inaczej pominięte.
std::optional<std::string> display(std::string s, std::size_t max) {
    const auto cps = common::utf8_to_utf32(s);
    if (!cps || cps->empty() || cps->size() > max ||
        std::ranges::any_of(*cps, [](char32_t c) { return c < 0x20 || (c >= 0x7F && c < 0xA0); })) {
        return std::nullopt;
    }
    return s;
}

std::vector<std::string> genres_of(std::string_view s) {
    std::vector<std::string> out;
    while (!s.empty() && out.size() < 16) {
        const std::size_t end = std::min(s.find(';'), s.size());
        std::string_view one = s.substr(0, end);
        s.remove_prefix(std::min(end + 1, s.size()));
        while (one.starts_with(' ')) {
            one.remove_prefix(1);
        }
        while (one.ends_with(' ')) {
            one.remove_suffix(1);
        }
        if (auto g = display(std::string(one), 64); g && !std::ranges::contains(out, *g)) {
            out.push_back(std::move(*g));
        }
    }
    return out;
}

std::optional<std::string> date_of(const std::string& s) {
    std::string day = s.substr(0, 10);  // bywa z godziną
    if (day.size() != 10 || day[4] != '-' || day[7] != '-') {
        return std::nullopt;
    }
    const auto y = number<int>(std::string_view(day).substr(0, 4));
    const auto m = number<unsigned>(std::string_view(day).substr(5, 2));
    const auto d = number<unsigned>(std::string_view(day).substr(8, 2));
    if (!y || !m || !d || *y < 1950 || *y > 2100 ||
        !std::chrono::year_month_day(std::chrono::year(*y), std::chrono::month(*m), std::chrono::day(*d))
             .ok()) {
        return std::nullopt;
    }
    return day;
}

struct Entry {
    std::int64_t id = 0;  // numer pozycji w bazie, 0 = nie znaleziona
    std::string overview;
    api::GameMeta meta;
    std::optional<int> year;
    std::optional<int> players;
};

Entry read_entry(std::string_view game) {
    Entry e;
    e.overview = xml_child(game, "Overview");
    if (!common::is_valid_utf8(e.overview) || e.overview.size() > kMaxOverview) {
        e.overview.clear();
    }
    e.meta.developer = display(xml_child(game, "Developer"), 256);
    e.meta.publisher = display(xml_child(game, "Publisher"), 256);
    if (auto g = genres_of(xml_child(game, "Genres")); !g.empty()) {
        e.meta.genres = std::move(g);
    }
    e.meta.release_date = date_of(xml_child(game, "ReleaseDate"));
    e.year = number<int>(xml_child(game, "ReleaseYear"));
    if (!e.year && e.meta.release_date) {
        e.year = number<int>(std::string_view(*e.meta.release_date).substr(0, 4));
    }
    if (e.year && (*e.year < 1950 || *e.year > 2100)) {
        e.year.reset();
    }
    if (const auto n = number<int>(xml_child(game, "MaxPlayers")); n && *n >= 1 && *n <= 1000) {
        e.players = n;
    }
    return e;
}

using Wanted =
    std::map<std::pair<std::string, std::string>, std::vector<std::int64_t>>;  // (platforma, klucz)

struct Library {
    std::vector<std::int64_t> ids;
    std::string fingerprint;  // zmienia się z każdą grą, tytułem i platformą
    Wanted wanted;
    std::unordered_map<std::int64_t, std::vector<std::int64_t>>
        pinned;  // pozycja → gry (administrator, 8-70)
    std::unordered_set<std::string> platforms;
};

// Wiersz spisu do wyszukiwania (8-70).
struct NameRow {
    std::string platform;
    std::string key;
    std::int64_t id = 0;
    std::string name;
    std::optional<int> year;
};
struct Matched {
    std::unordered_map<std::int64_t, Entry> entries;
    std::vector<NameRow> names;
};

std::expected<Library, std::string> read_library(db::Database& db) {
    auto st = db.prepare(
        "SELECT g.id, COALESCE(m.title, g.title), COALESCE(s.launchbox_platform, ''), "
        "COALESCE(m.launchbox_id, 0) FROM games g LEFT JOIN description_match m ON m.game_id = g.id "
        "LEFT JOIN systems s ON s.id = g.system_id WHERE g.source = 'emu' AND g.deleted = 0 ORDER BY g.id");
    Library out;
    crypto::Sha256 hash;
    while (st) {
        const auto row = st->step();
        if (!row) {
            break;
        }
        if (!*row) {
            out.fingerprint = crypto::to_hex(hash.finalize());
            return out;
        }
        const std::string line = std::to_string(st->column_int(0)) + '\t' + st->column_text(1) + '\t' +
                                 st->column_text(2) + '\t' + std::to_string(st->column_int(3)) + '\n';
        hash.update(std::string_view(line));
        out.ids.push_back(st->column_int(0));
        std::string key = launchbox_key(st->column_text(1));
        std::string platform = st->column_text(2);
        if (platform.empty()) {
            continue;
        }
        out.platforms.insert(platform);
        if (st->column_int(3) != 0) {
            out.pinned[st->column_int(3)].push_back(st->column_int(0));
        } else if (!key.empty()) {
            out.wanted[{std::move(platform), std::move(key)}].push_back(st->column_int(0));
        }
    }
    return db_fail();
}

constexpr std::array<XmlElement, 2> kElements{XmlElement{"<Game>", "</Game>"},
                                              XmlElement{"<GameAlternateName>", "</GameAlternateName>"}};

// Ucięta paczka wygląda jak baza bez części gier, a brak gry w bazie kasuje jej opis.
bool ends_properly(const fs::path& xml) {
    std::ifstream in(xml, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : 0;
    const std::streamoff tail = std::min<std::streamoff>(size, 64);
    std::string end(static_cast<std::size_t>(tail), '\0');
    in.seekg(size - tail);
    in.read(end.data(), tail);
    return in && end.contains("</LaunchBox>");
}

// Gra z biblioteki → dane. Dwa przejścia po pliku: wybór najlepszej pozycji dla każdego tytułu, potem dane
// tylko wybranych (cała baza to setki MB).
std::expected<Matched, std::string> match(const fs::path& xml, const Library& library) {
    const Wanted& wanted = library.wanted;
    using Score = std::tuple<bool, bool, std::int64_t>;  // nazwa alternatywna, bez opisu, numer w bazie
    struct Known {
        std::string platform;
        bool no_overview = false;
        std::string name;
        std::optional<int> year;
    };
    if (!ends_properly(xml)) {
        return std::unexpected("baza LaunchBox niepełna albo w nieznanym formacie");
    }
    std::unordered_map<std::int64_t, Known> known;
    std::vector<std::pair<std::int64_t, std::string>> alternates;
    std::map<std::pair<std::string, std::string>, Score> best;
    const auto offer = [&](const std::string& platform, std::string key, const Score& score) {
        std::pair at{platform, std::move(key)};
        if (!wanted.contains(at)) {
            return;
        }
        const auto [it, added] = best.try_emplace(std::move(at), score);
        if (!added) {
            it->second = std::min(it->second, score);
        }
    };
    Matched out;
    const auto list = [&](std::int64_t id, const Known& k, const std::string& key) {
        if (!key.empty() && !k.name.empty()) {
            out.names.push_back({k.platform, key, id, k.name, k.year});
        }
    };
    if (auto r = for_each_xml_element(
            xml, kElements,
            [&](std::size_t kind, std::string_view e) {
                const auto id = number<std::int64_t>(xml_child(e, "DatabaseID"));
                if (!id) {
                    return;
                }
                if (kind == 1) {
                    if (std::string key = launchbox_key(xml_child(e, "AlternateName"));
                        !key.empty() && alternates.size() < kMaxKnown) {
                        alternates.emplace_back(*id, std::move(key));
                    }
                    return;
                }
                std::string platform = xml_child(e, "Platform");
                if (!library.platforms.contains(platform) || known.size() >= kMaxKnown) {
                    return;
                }
                const bool no_overview = !e.contains("<Overview>");
                std::string name = xml_child(e, "Name");
                std::string key = launchbox_key(name);
                Known one{std::move(platform), no_overview, api::clean_text(name), read_entry(e).year};
                list(*id, one, key);
                offer(one.platform, std::move(key), {false, no_overview, *id});
                known.insert_or_assign(*id, std::move(one));
            });
        !r) {
        return std::unexpected(r.error());
    }
    if (known.empty()) {
        return std::unexpected("baza LaunchBox bez gier znanych systemów");  // nie kasuj opisów
    }
    for (auto& [id, key] : alternates) {
        if (const auto it = known.find(id); it != known.end()) {
            list(id, it->second, key);
            offer(it->second.platform, std::move(key), {true, it->second.no_overview, id});
        }
    }
    auto chosen = library.pinned;
    for (const auto& [at, score] : best) {
        const auto& games = wanted.at(at);
        auto& at_entry = chosen[std::get<2>(score)];
        at_entry.insert(at_entry.end(), games.begin(), games.end());
    }
    if (auto r = for_each_xml_element(xml, std::span(kElements).first(1),
                                      [&](std::size_t, std::string_view e) {
                                          const auto id = number<std::int64_t>(xml_child(e, "DatabaseID"));
                                          const auto it = id ? chosen.find(*id) : chosen.end();
                                          if (it == chosen.end()) {
                                              return;
                                          }
                                          Entry entry = read_entry(e);
                                          entry.id = *id;
                                          for (const std::int64_t game : it->second) {
                                              out.entries.insert_or_assign(game, entry);
                                          }
                                      });
        !r) {
        return std::unexpected(r.error());
    }
    return out;
}

// Zapis jednej gry; `false` = nic się nie zmieniło.
db::DbResult<bool> save(infra::GameStore& games, infra::LibraryStore& library, db::Database& db,
                        std::int64_t id, const Entry& e, std::int64_t now_ms) {
    bool changed = false;
    auto entry = db.prepare(
        "UPDATE games SET launchbox_id = NULLIF(?2, 0) WHERE id = ?1 AND COALESCE(launchbox_id, 0) <> ?2");
    if (!entry) {
        return std::unexpected(entry.error());
    }
    ES_TRY(entry->bind_int(1, id));
    ES_TRY(entry->bind_int(2, e.id));
    ES_TRY(entry->step());
    auto old = db.prepare(
        "SELECT (SELECT text_raw FROM descriptions WHERE game_id = ?1 AND source = 'launchbox' AND lang = "
        "'en'), "
        "(SELECT year FROM games WHERE id = ?1), (SELECT players FROM game_meta WHERE game_id = ?1)");
    if (!old) {
        return std::unexpected(old.error());
    }
    ES_TRY(old->bind_int(1, id));
    ES_TRY(old->step());
    const std::string had = old->column_text(0);
    const std::optional<int> had_year =
        old->column_is_null(1) ? std::nullopt : std::optional(static_cast<int>(old->column_int(1)));
    const std::optional<int> had_players =
        old->column_is_null(2) ? std::nullopt : std::optional(static_cast<int>(old->column_int(2)));
    if (had != e.overview) {
        changed = true;
        const auto blocks = domain::sanitize_description(domain::text_as_html(e.overview));
        if (blocks.empty()) {
            auto del = db.prepare("DELETE FROM descriptions WHERE game_id = ?1 AND source = 'launchbox'");
            if (!del) {
                return std::unexpected(del.error());
            }
            ES_TRY(del->bind_int(1, id));
            ES_TRY(del->step());
        } else {
            infra::DescriptionRow row;
            row.source = api::DescriptionSource::launchbox;
            row.lang = "en";
            row.text_raw = e.overview;
            row.blocks_json = api::to_json(blocks);
            row.fetched_at = now_ms;
            row.checked_at = now_ms;
            ES_TRY(games.save_description(id, row));
        }
    }
    auto meta = games.meta(id);
    if (!meta) {
        return std::unexpected(meta.error());
    }
    const api::GameMeta before = meta->value_or(api::GameMeta{});
    api::GameMeta after = e.meta;
    after.serial = before.serial;
    after.discs = before.discs;
    if (after != before) {
        changed = true;
        ES_TRY(games.save_meta(id, after));
    }
    if (had_players != e.players) {
        auto up = db.prepare(
            "INSERT INTO game_meta(game_id, players) VALUES(?1, ?2) "
            "ON CONFLICT(game_id) DO UPDATE SET players = excluded.players");
        if (!up) {
            return std::unexpected(up.error());
        }
        ES_TRY(up->bind_int(1, id));
        ES_TRY(e.players ? up->bind_int(2, *e.players) : up->bind_null(2));
        ES_TRY(up->step());
    }
    if (had_year != e.year) {
        auto up = db.prepare("UPDATE games SET year = ?2 WHERE id = ?1");
        if (!up) {
            return std::unexpected(up.error());
        }
        ES_TRY(up->bind_int(1, id));
        ES_TRY(e.year ? up->bind_int(2, *e.year) : up->bind_null(2));
        ES_TRY(up->step());
    }
    // Rok, gatunki, producent i liczba graczy są na liście klientów.
    if (had_year != e.year || had_players != e.players || after.genres != before.genres ||
        after.developer != before.developer) {
        changed = true;
        ES_TRY(library.log_game(id, false));
    }
    return changed;
}

// Spis do wyszukiwania, platforma po platformie.
bool save_names(db::Database& db, std::vector<NameRow>& names) {
    std::ranges::stable_sort(names, {}, &NameRow::platform);
    for (auto at = names.begin(); at != names.end();) {
        const auto end = std::ranges::find_if(at, names.end(),
                                              [&](const NameRow& n) { return n.platform != at->platform; });
        auto tx = db.begin();
        auto drop = db.prepare("DELETE FROM launchbox_names WHERE platform = ?1");
        if (!tx || !drop || !drop->bind_text(1, at->platform) || !drop->step()) {
            return false;
        }
        auto s = db.prepare(
            "INSERT OR IGNORE INTO launchbox_names(platform, key, id, name, year) VALUES(?1, ?2, ?3, ?4, "
            "?5)");
        for (; at != end; ++at) {
            if (!s || !s->reset() || !s->bind_text(1, at->platform) || !s->bind_text(2, at->key) ||
                !s->bind_int(3, at->id) || !s->bind_text(4, at->name) ||
                !(at->year ? s->bind_int(5, *at->year) : s->bind_null(5)) || !s->step()) {
                return false;
            }
        }
        if (!tx->commit()) {
            return false;
        }
        app::DbLock::unlocked([] {});  // klienci między platformami
    }
    return true;
}

struct Download {
    std::uint64_t size = 0;
    std::string etag;
};

std::expected<Download, std::string> latest(const EmuNet& net) {
    net::PublicRequest r;
    r.method = bhttp::verb::head;
    r.url = kLaunchboxUrl;
    const auto res = net.send(r);
    if (!res || res->result_int() != 200) {
        return std::unexpected("baza LaunchBox: " +
                               (res ? "HTTP " + std::to_string(res->result_int()) : res.error().message));
    }
    Download d{number<std::uint64_t>(std::string_view((*res)[bhttp::field::content_length])).value_or(0),
               std::string((*res)[bhttp::field::etag])};
    if (d.size == 0 || d.size > kMaxZip || d.etag.empty() || d.etag.size() > 128) {
        return std::unexpected("baza LaunchBox: odpowiedź bez rozmiaru albo wersji");
    }
    return d;
}

// `restart` = serwis ma już inną paczkę: pobrana część do niczego się nie nadaje.
std::expected<void, std::string> fetch_piece(const EmuNet& net, const fs::path& part, std::uint64_t from,
                                             const Download& d, bool& restart) {
    const std::uint64_t to = std::min(from + kPiece, d.size) - 1;
    net::PublicRequest r;
    r.url = kLaunchboxUrl;
    r.headers = {{"Range", "bytes=" + std::to_string(from) + "-" + std::to_string(to)}, {"If-Range", d.etag}};
    const auto res = net.send(r);
    if (!res || res->result_int() != 206 || res->body().size() != to - from + 1) {
        // Inna paczka przychodzi w całości: 200 albo ponad limit odpowiedzi klienta HTTPS.
        restart = res ? res->result_int() == 200 || res->result_int() == 206 || res->result_int() == 416
                      : res.error().code == net::NetErrc::too_large;
        return std::unexpected(
            "baza LaunchBox: pobieranie przerwane" +
            (res ? " (HTTP " + std::to_string(res->result_int()) + ")" : ": " + res.error().message));
    }
    std::ofstream out(part, std::ios::binary | std::ios::app);
    out.write(res->body().data(), static_cast<std::streamsize>(res->body().size()));
    out.close();
    return out ? std::expected<void, std::string>{} : std::unexpected("baza LaunchBox: zapis na dysk");
}

std::optional<Download> parse_download(const std::optional<std::string>& s) {
    if (!s) {
        return std::nullopt;
    }
    const std::size_t space = s->find(' ');
    if (space == std::string::npos) {
        return std::nullopt;
    }
    const auto size = number<std::uint64_t>(std::string_view(*s).substr(0, space));
    return size ? std::optional(Download{*size, s->substr(space + 1)}) : std::nullopt;
}

}  // namespace

std::string launchbox_key(std::string_view title) {
    static const std::regex kTag(R"(\s*[\(\[][^\)\]]*[\)\]])");
    static const std::regex kArticle(R"(^(.*?),\s+(the|a|an)(?![a-z])(.*)$)");
    static const std::regex kLeading(R"(^\s*(the|an|a)\s+)");
    std::string s(title.substr(0, 512));
    std::ranges::transform(
        s, s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    s = std::regex_replace(s, kTag, " ");
    if (std::smatch m; std::regex_match(s, m, kArticle)) {
        s = m[2].str() + " " + m[1].str() + " " + m[3].str();
    }
    std::string with_and;
    for (const char c : s) {
        if (c == '&') {
            with_and += " and ";
        } else {
            with_and.push_back(c);
        }
    }
    s = std::regex_replace(with_and, kLeading, "", std::regex_constants::format_first_only);
    const bool foreign = std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
    std::erase_if(s, [](char c) { return !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')); });
    if (foreign && std::ranges::none_of(s, [](char c) { return c >= 'a' && c <= 'z'; })) {
        return {};  // z „ドラゴン 2” zostałoby samo „2”
    }
    return s;
}

std::expected<LaunchboxImport, std::string> import_launchbox(
    db::Database& db, const fs::path& xml, std::int64_t now_ms,
    const std::function<void(std::size_t, std::size_t)>& on_progress) {
    const auto library = read_library(db);
    if (!library) {
        return std::unexpected(library.error());
    }
    const auto rev = description_match_rev(db);
    if (!rev) {
        return db_fail();
    }
    auto matched = app::DbLock::unlocked([&] { return match(xml, *library); });
    if (!matched) {
        return std::unexpected(matched.error());
    }
    const auto* entries = &matched->entries;
    LaunchboxImport out{library->ids.size(), entries->size(), 0};
    const auto described = db.query_text(
        "SELECT count(*) FROM descriptions d JOIN games g ON g.id = d.game_id "
        "WHERE d.source = 'launchbox' AND g.deleted = 0");
    if (!described) {
        return db_fail();
    }
    // Nagły ubytek to zmiana formatu albo nazw platform u wydawcy, nie powód do kasowania opisów.
    if (entries->size() < number<std::size_t>(described->value_or("0")).value_or(0) / 2) {
        return std::unexpected("baza LaunchBox pasuje do znacznie mniejszej liczby gier niż ostatnio");
    }
    if (!save_names(db, matched->names)) {
        return db_fail();
    }
    infra::GameStore games(db);
    infra::LibraryStore changes(db);
    const Entry none;
    for (std::size_t from = 0; from < library->ids.size(); from += kBatch) {
        const std::size_t to = std::min(from + kBatch, library->ids.size());
        auto tx = db.begin();
        const auto rev_now = description_match_rev(db);
        if (!tx || !rev_now) {
            return db_fail();
        }
        if (*rev_now != *rev) {
            return out;  // poprawka administratora w trakcie: `launchbox_step` zaczyna od nowa
        }
        for (std::size_t i = from; i < to; ++i) {
            const auto it = entries->find(library->ids[i]);
            const auto changed =
                save(games, changes, db, library->ids[i], it == entries->end() ? none : it->second, now_ms);
            if (!changed) {
                return db_fail();
            }
            out.changed += *changed ? 1U : 0U;
        }
        if (!tx->commit()) {
            return db_fail();
        }
        if (on_progress) {
            on_progress(to, library->ids.size());
        }
        app::DbLock::unlocked([] {});  // klienci między paczkami
    }
    return out;
}

namespace {

// Bez `fs::file_size`: w STL daje fałszywy alarm clang-tidy (EnumCastOutOfRange).
std::uint64_t size_or_zero(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    return in ? static_cast<std::uint64_t>(in.tellg()) : 0;
}

}  // namespace

app::JobStep launchbox_step(app::JobContext& c, db::Database& db, const EmuNet& net,
                            const archive::ArchiveExtractor& extractor, const fs::path& dir,
                            std::int64_t now_ms) {
    const auto retry = [](std::string why) { return app::JobStep{app::JobOutcome::retry, std::move(why)}; };
    infra::SettingsStore settings(db);
    const fs::path zip = dir / "Metadata.zip";
    const fs::path part = dir / "Metadata.zip.part";
    std::error_code ec;
    const auto any_game = db.query_text("SELECT id FROM games WHERE source = 'emu' AND deleted = 0 LIMIT 1");
    const auto saved = c.checkpoint(kDownload);
    auto etag = settings.text(kEtagKey);
    const auto checked = settings.text(kCheckedKey);
    if (!any_game || !saved || !etag || !checked) {
        return retry("opisy LaunchBox: baza");
    }
    if (!*any_game) {
        return {};  // bez gier z ROM-ów nic nie jest pobierane
    }
    auto download = parse_download(*saved);
    const bool have = fs::exists(zip, ec) && *etag;
    if (!download &&
        (!have || now_ms - number<std::int64_t>(checked->value_or("")).value_or(0) >= kRefreshMs)) {
        auto l = latest(net);
        if (!l) {
            return retry(l.error());
        }
        if (have && l->etag == **etag) {
            if (!settings.set_text(kCheckedKey, std::to_string(now_ms))) {
                return retry("opisy LaunchBox: baza");
            }
        } else {
            fs::create_directories(dir, ec);
            fs::remove(part, ec);
            if (!c.set_checkpoint(kDownload, std::to_string(l->size) + " " + l->etag)) {
                return retry("opisy LaunchBox: baza");
            }
            download = std::move(*l);
        }
    }
    if (download) {
        std::uint64_t at = size_or_zero(part);
        if (at < download->size) {
            bool restart = false;
            if (auto r = fetch_piece(net, part, at, *download, restart); !r) {
                if (restart) {
                    std::ignore = c.set_checkpoint(kDownload, "");
                }
                return retry(r.error());
            }
            at = std::min(at + kPiece, download->size);
            std::ignore = c.set_progress(static_cast<std::int64_t>(at),
                                         static_cast<std::int64_t>(download->size), "download");
        }
        if (at < download->size) {
            return {app::JobOutcome::more};
        }
        fs::rename(part, zip, ec);
        if (ec || !settings.set_text(kEtagKey, download->etag) ||
            !settings.set_text(kCheckedKey, std::to_string(now_ms)) || !c.set_checkpoint(kDownload, "")) {
            return retry("opisy LaunchBox: zapis paczki");
        }
        *etag = download->etag;
    }
    const auto library = read_library(db);
    const auto done = settings.text(kDoneKey);
    const auto rev = description_match_rev(db);
    if (!library || !done || !rev) {
        return retry("opisy LaunchBox: baza");
    }
    const std::string state =
        etag->value_or("") + "|" + library->fingerprint + "|" + std::to_string(kImportRev) + "|" + *rev;
    if (*done == state) {
        return {};
    }
    std::ignore = c.set_progress(0, 0, "unpack");
    const fs::path work = dir / "xml";
    const auto unpacked = app::DbLock::unlocked([&] {
        fs::remove_all(work, ec);
        archive::ExtractLimits limits;
        limits.max_bytes = std::uint64_t{2} << 30U;
        limits.max_files = 100;
        limits.timeout = std::chrono::minutes{10};  // pół gigabajta na zajętym dysku
        return extractor.extract(zip, work, limits);
    });
    std::expected<LaunchboxImport, std::string> r = std::unexpected(unpacked ? "" : unpacked.error());
    if (unpacked) {
        r = import_launchbox(db, work / "Metadata.xml", now_ms, [&c](std::size_t n, std::size_t total) {
            std::ignore =
                c.set_progress(static_cast<std::int64_t>(n), static_cast<std::int64_t>(total), "save");
        });
    }
    app::DbLock::unlocked([&] { fs::remove_all(work, ec); });
    if (!r) {
        // Pełny dysk albo limit czasu to nie wina paczki; trwały błąd = pobierz ją raz od nowa.
        if (!unpacked && c.job().attempts == kBrokenZipAttempt) {
            fs::remove(zip, ec);
        }
        return retry("opisy LaunchBox: " + r.error());
    }
    const auto rev_now = description_match_rev(db);
    if (!rev_now || !settings.set_text(kDoneKey, state)) {
        return retry("opisy LaunchBox: baza");
    }
    if (*rev_now != *rev) {
        return {app::JobOutcome::more};
    }
    std::cerr << "es-server: opisy LaunchBox: " << r->matched << " z " << r->games << " gier, zmienione "
              << r->changed << '\n';
    return {};
}

}  // namespace es::srv::emu
