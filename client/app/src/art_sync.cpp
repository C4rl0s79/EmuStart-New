#include "es/cli/app/art_sync.hpp"

#include "db_write.hpp"

#include "es/api/dto.hpp"
#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
#include <iterator>
#include <ranges>
#include <span>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;
using api::MediaKind;

constexpr std::int64_t kDay = 24LL * 3600 * 1000;
constexpr std::int64_t kSearchAgain = 30 * kDay;  // brak wyniku wygasa: dostawcom przybywa grafik
constexpr std::int64_t kDownloadAgain = kDay;
constexpr std::size_t kPushEvery = 50;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, "grafiki dostawców: " + std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

using detail::Bind;

template <class Fill>
ClientResult<void> write(db::Database& db, db::Sql sql, Fill&& fill) {
    if (auto r = detail::write_row(db, sql, std::forward<Fill>(fill)); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> save_choice(db::Database& db, const api::ArtChoice& c, bool pending) {
    if (!c.provider) {
        return write(
            db,
            db::Sql(
                "DELETE FROM art_choice WHERE target = ?1 AND kind = ?2 AND animated = ?3 AND manual = ?4"),
            [&](Bind& b) { b.text(c.target).text(api::to_string(c.kind)).num(c.animated).num(c.manual); });
    }
    return write(db,
                 db::Sql("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
                         "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7) ON CONFLICT(target, kind, animated, manual) "
                         "DO UPDATE SET displayed_sha256 = COALESCE((SELECT sha256 FROM art_image "
                         "WHERE provider = art_choice.provider AND ref = art_choice.ref), displayed_sha256), "
                         "provider = excluded.provider, ref = excluded.ref, pending = excluded.pending"),
                 [&](Bind& b) {
                     b.text(c.target).text(api::to_string(c.kind)).num(c.animated).num(c.manual);
                     b.text(api::to_string(*c.provider)).text(c.ref).num(pending);
                 });
}

// Automatyczny wybór, którego bez klucza nie da się pobrać, zostaje dla innych komputerów konta. Zastępczy ma
// `manual` = -1: nie idzie na serwer i ustępuje obu pozostałym.
ClientResult<void> save_found(db::Database& db, const api::ArtChoice& c) {
    auto s = db.prepare(
        "SELECT 1 FROM art_choice WHERE target = ?1 AND kind = ?2 AND animated = 0 AND manual = 0");
    if (!s) {
        return from_db(s.error());
    }
    Bind b{&*s};
    b.text(c.target).text(api::to_string(c.kind));
    const auto held = b.r ? s->step() : db::DbResult<bool>(std::unexpected(b.r.error()));
    if (!held) {
        return from_db(held.error());
    }
    if (!*held) {
        return save_choice(db, c, true);
    }
    return write(db,
                 db::Sql("INSERT OR REPLACE INTO art_choice(target, kind, animated, manual, provider, ref, "
                         "pending) VALUES(?1, ?2, 0, -1, ?3, ?4, 0)"),
                 [&](Bind& q) {
                     q.text(c.target).text(api::to_string(c.kind));
                     q.text(api::to_string(*c.provider)).text(c.ref);
                 });
}

}  // namespace

bool replaces_store(std::string_view target, MediaKind kind) {
    return ((kind == MediaKind::logo || kind == MediaKind::hero) && target.starts_with("gog:")) ||
           ((kind == MediaKind::cover || kind == MediaKind::hero) && target.starts_with("emu:"));
}

// Wybory skopiowane od pierwszego gracza (6d-1): konto, które ma już własne na serwerze, zostaje przy swoich.
ClientResult<void> ArtSync::settle_copied(Session& session, db::Database& db) {
    const auto copied = db.query_text("SELECT 1 FROM art_choice WHERE pending = 2 LIMIT 1");
    if (!copied) {
        return from_db(copied.error());
    }
    if (!*copied) {
        return {};
    }
    auto res =
        session.send(net::Request{http::verb::get, "/api/v1/me/art-choices?since=0", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    const auto page = res->result_int() == 200 ? api::parse_art_choice_page(res->body())
                                               : api::ParseResult<api::ArtChoicePage>{};
    if (res->result_int() != 200 || !page) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    if (auto r =
            db.execute(page->items.empty() ? db::Sql("UPDATE art_choice SET pending = 1 WHERE pending = 2")
                                           : db::Sql("DELETE FROM art_choice WHERE pending = 2"));
        !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> ArtSync::choose(Session& session, db::Database& db, const api::ArtChoice& choice) {
    if (auto r = settle_copied(session, db); !r) {
        return r;
    }
    api::ArtChoiceReport report{{choice}};
    // Ostatni wybór wygrywa (7-30): nieruchoma usuwa animację, a „domyślna” oba wybory. Pod animacją
    // nieruchoma zostaje.
    if (!choice.animated || !choice.provider) {
        report.items.push_back({choice.target, choice.kind, !choice.animated, std::nullopt, {}, true});
    }
    auto res = session.send(
        net::Request{http::verb::put, "/api/v1/me/art-choices", api::to_json(report), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 204) {
        return fail(ClientErrc::protocol,
                    "zapis wyboru odrzucony (" + std::to_string(res->result_int()) + ")");
    }
    for (const api::ArtChoice& c : report.items) {
        if (auto r = save_choice(db, c, false); !r) {
            return r;
        }
    }
    return {};
}

ClientResult<ArtSync::Matches> ArtSync::matches(db::Database& db) {
    auto s = db.prepare("SELECT target, provider, provider_game, title FROM art_match");
    if (!s) {
        return from_db(s.error());
    }
    Matches out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        if (const auto p = api::parse<api::ArtProvider>(s->column_text(1))) {
            out.insert_or_assign({s->column_text(0), *p}, Match{s->column_text(2), s->column_text(3)});
        }
    }
}

ClientResult<void> ArtSync::remember(db::Database& db, const std::string& target, api::ArtProvider provider,
                                     const Match& match) {
    const db::Sql drop("DELETE FROM art_match WHERE target = ?1 AND provider = ?2");
    const auto key = [&](Bind& b) { b.text(target).text(api::to_string(provider)); };
    if (match.id.empty()) {
        if (auto r = write(db, drop, key); !r) {
            return r;
        }
    } else if (auto r =
                   write(db,
                         db::Sql("INSERT OR REPLACE INTO art_match(target, provider, provider_game, title) "
                                 "VALUES(?1, ?2, ?3, ?4)"),
                         [&](Bind& b) {
                             b.text(target).text(api::to_string(provider)).text(match.id).text(match.title);
                         });
               !r) {
        return r;
    }
    return write(db, db::Sql("DELETE FROM art_search WHERE target = ?1 AND provider = ?2"), key);
}

ClientResult<void> ArtSync::pull() {
    for (int n = 0; n < 1000; ++n) {  // zepsuty serwer: `more` bez końca
        auto rev = db_->query_text("SELECT value FROM meta WHERE key = 'art_rev'");
        if (!rev) {
            return from_db(rev.error());
        }
        auto res = session_->send(net::Request{
            http::verb::get, "/api/v1/me/art-choices?since=" + rev->value_or("0"), {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200) {
            return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
        }
        const auto page = api::parse_art_choice_page(res->body());
        if (!page || (page->more && std::to_string(page->rev) == rev->value_or("0"))) {
            return fail(ClientErrc::protocol, "odpowiedź spoza kontraktu");  // `more` bez postępu = pętla
        }
        auto tx = db_->begin();
        if (!tx) {
            return from_db(tx.error());
        }
        const auto full = detail::take_full(*db_, "art");
        if (!full) {
            return from_db(full.error());
        }
        // Od zera: ręczne wybory ma serwer, poza grami Steam, których nie zna; automatyczne działają bez
        // niego.
        if (*full) {
            if (auto r = db_->execute("DELETE FROM art_choice WHERE pending = 0 AND manual = 1 AND "
                                      "target NOT LIKE 'steam:%'");
                !r) {
                return from_db(r.error());
            }
        }
        for (const api::ArtChoice& c : page->items) {
            if (auto r = save_choice(*db_, c, false); !r) {
                return r;
            }
        }
        if (auto r = write(*db_, db::Sql("INSERT OR REPLACE INTO meta(key, value) VALUES('art_rev', ?1)"),
                           [&](Bind& b) { b.text(std::to_string(page->rev)); });
            !r) {
            return r;
        }
        if (auto c = tx->commit(); !c) {
            return from_db(c.error());
        }
        changed_ = changed_ || !page->items.empty();
        if (!page->more) {
            return {};
        }
    }
    return fail(ClientErrc::protocol, "za dużo stron");
}

ClientResult<void> ArtSync::push() {
    for (;;) {
        auto s = db_->prepare(
            "SELECT target, kind, animated, manual, provider, ref FROM art_choice WHERE pending = 1 LIMIT "
            "500");
        if (!s) {
            return from_db(s.error());
        }
        api::ArtChoiceReport report;
        for (;;) {
            auto row = s->step();
            if (!row) {
                return from_db(row.error());
            }
            if (!*row) {
                break;
            }
            const auto kind = api::parse<MediaKind>(s->column_text(1));
            if (kind) {
                report.items.push_back({s->column_text(0), *kind, s->column_int(2) != 0,
                                        api::parse<api::ArtProvider>(s->column_text(4)), s->column_text(5),
                                        s->column_int(3) != 0});
            }
        }
        if (report.items.empty()) {
            return {};
        }
        auto res = session_->send(
            net::Request{http::verb::put, "/api/v1/me/art-choices", api::to_json(report), std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 204) {
            return fail(ClientErrc::protocol,
                        "zapis wyboru odrzucony (" + std::to_string(res->result_int()) + ")");
        }
        // Tylko wysłane wartości: gracz mógł w tym czasie wybrać inną grafikę (8-36).
        for (const api::ArtChoice& c : report.items) {
            if (auto r = c.provider
                             ? write(*db_,
                                     db::Sql("UPDATE art_choice SET pending = 0 WHERE target = ?1 AND "
                                             "kind = ?2 AND animated = ?3 AND manual = ?4 AND provider "
                                             "= ?5 AND ref = ?6"),
                                     [&](Bind& b) {
                                         b.text(c.target).text(api::to_string(c.kind));
                                         b.num(c.animated).num(c.manual);
                                         b.text(api::to_string(*c.provider)).text(c.ref);
                                     })
                             : save_choice(*db_, c, false);
                !r) {
                return r;
            }
        }
    }
}

ClientResult<bool> ArtSync::begin() {
    queue_.clear();
    asking_.clear();
    // 7-37: gra nie czeka na wolnego dostawcę, zanim zapyta szybkich.
    std::ranges::stable_partition(options_.providers, [](const auto& p) { return !p.extra; });
    waiting_ = std::vector<std::list<Job>>(options_.providers.size());
    if (auto known = matches(*db_)) {
        matches_ = std::move(*known);
    } else {
        return std::unexpected(std::move(known.error()));
    }
    downloads_.clear();
    at_ = finished_ = extra_ = extra_done_ = downloaded_ = files_ = files_total_ = 0;
    files_done_ = false;
    look_for_files_ = true;
    closed_.clear();
    off_.assign(options_.providers.size(), false);
    free_at_.assign(options_.providers.size(), {});
    for (std::size_t p = 0; p < free_at_.size(); ++p) {
        if (const auto it = options_.pauses.find(options_.providers[p].provider);
            it != options_.pauses.end()) {
            free_at_[p] = it->second;
        }
    }
    if (auto r = check_files(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = settle_copied(*session_, *db_); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = push(); !r) {  // wybory zapisane przed przerwaniem
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = pull(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    ready_ = 0;
    if (!options_.providers.empty()) {
        // Gry, o które niedawno pytano już wszystkie serwisy.
        std::unordered_map<std::string, std::size_t> asked;
        std::unordered_set<std::string> asked_first;
        auto known = db_->prepare("SELECT target, provider, title FROM art_search WHERE retry_at > ?1");
        if (!known) {
            return from_db(known.error());
        }
        if (auto b = known->bind_int(1, options_.now()); !b) {
            return from_db(b.error());
        }
        for (;;) {
            auto row = known->step();
            if (!row) {
                return from_db(row.error());
            }
            if (!*row) {
                break;
            }
            const std::string provider = known->column_text(1);
            if (std::ranges::any_of(options_.providers, [&](const ArtProviderClient& p) {
                    return api::to_string(p.provider) == provider;
                })) {
                const std::string game = known->column_text(0) + '\n' + known->column_text(2);
                ++asked[game];
                if (api::to_string(options_.providers.front().provider) == provider) {
                    asked_first.insert(game);
                }
            }
        }
        auto s = db_->prepare(
            "SELECT l.game_id, l.title, l.year, "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'cover' AND l.game_id "
            "NOT LIKE 'emu:%') OR "  // zgodnie z `replaces_store`
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'cover' AND "
            "c.animated = 0 AND (instr(?1, ',' || c.provider || ',') = 0 OR c.displayed_sha256 IS NOT NULL "
            "OR EXISTS(SELECT 1 FROM "
            "art_image i WHERE i.provider = c.provider AND i.ref = c.ref AND i.sha256 IS NOT NULL))), "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'background'), "
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'hero' AND c.animated "
            "= 0 AND (instr(?1, ',' || c.provider || ',') = 0 OR c.displayed_sha256 IS NOT NULL OR "
            "EXISTS(SELECT 1 FROM "
            "art_image i WHERE i.provider = c.provider AND i.ref = c.ref AND i.sha256 IS NOT NULL))), "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'logo'), "
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'logo' AND c.animated "
            "= 0 AND (instr(?1, ',' || c.provider || ',') = 0 OR c.displayed_sha256 IS NOT NULL OR "
            "EXISTS(SELECT 1 FROM "
            "art_image i WHERE i.provider = c.provider AND i.ref = c.ref AND i.sha256 IS NOT NULL))) "
            "FROM library l ORDER BY l.sort_title");
        if (!s) {
            return from_db(s.error());
        }
        // Bez klucza do serwisu jego grafika, której nie ma na dysku, jest nie do pobrania: gra szuka
        // zastępczej.
        std::string closed = ",";
        for (const auto p :
             {api::ArtProvider::iidb, api::ArtProvider::steamgriddb, api::ArtProvider::thegamesdb}) {
            if (!std::ranges::contains(options_.providers, p, &ArtProviderClient::provider)) {
                closed += api::to_string(p);
                closed += ',';
            }
        }
        if (auto b = s->bind_text(1, closed); !b) {
            return from_db(b.error());
        }
        for (;;) {
            auto row = s->step();
            if (!row) {
                return from_db(row.error());
            }
            if (!*row) {
                break;
            }
            Job job;
            job.target = s->column_text(0);
            if (s->column_int(3) == 0) {
                job.missing.push_back(MediaKind::cover);
            }
            // Kolumny: grafika sklepu, grafika dostawcy.
            for (const auto& [store, own, kind] :
                 {std::tuple{4, 5, MediaKind::hero}, std::tuple{6, 7, MediaKind::logo}}) {
                const bool enough = s->column_int(store) != 0 && !replaces_store(job.target, kind);
                if (!enough && s->column_int(own) == 0) {
                    job.missing.push_back(kind);
                }
            }
            if (job.missing.empty()) {
                ++ready_;
                continue;
            }
            const auto year = s->column_int(2);
            job.game = art_game(job.target, s->column_text(1),
                                year > 0 ? std::optional(static_cast<int>(year)) : std::nullopt);
            const std::string game = job.target + '\n' + job.game.title;
            const bool cover = !std::ranges::contains(job.missing, MediaKind::cover);
            if (const auto n = asked.find(game);
                (cover && asked_first.contains(game)) ||
                (n != asked.end() && n->second == options_.providers.size())) {
                ++ready_;
                continue;
            }
            queue_.push_back(std::move(job));
        }
    }
    auto files = db_->query_text(
        "SELECT count(*) FROM art_choice c LEFT JOIN art_image i ON i.provider = c.provider AND i.ref = "
        "c.ref "
        "WHERE c.animated = 0 AND i.sha256 IS NULL");
    if (!files) {
        return from_db(files.error());
    }
    files_total_ = std::stoull(files->value_or("0"));
    return files_total_ != 0 || !queue_.empty();
}

// Plik zapisany w bazie, a nieobecny na dysku (skasowany katalog), pobierze się ponownie.
ClientResult<void> ArtSync::check_files() {
    std::vector<std::string> known;
    std::vector<std::string> lost;
    {
        auto s = db_->prepare("SELECT DISTINCT sha256 FROM art_image WHERE sha256 IS NOT NULL");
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
            known.push_back(s->column_text(0));
        }
    }
    std::error_code ec;
    std::filesystem::create_directory(dir_, ec);  // usunięty folder; niedostępny odrzuci sprawdzenie niżej
    for (const auto& sha : known) {
        if (!crypto::sha256_from_hex(sha)) {
            return fail(ClientErrc::storage, "grafiki: nieprawidłowy identyfikator");
        }
        if (!std::filesystem::exists(dir_ / sha, ec)) {
            if (ec || !std::filesystem::is_directory(dir_, ec)) {
                return fail(ClientErrc::storage, "grafiki: brak dostępu do katalogu");
            }
            lost.push_back(sha);
        }
    }
    if (lost.empty()) {
        return {};
    }
    auto tx = db_->begin();
    if (!tx) {
        return from_db(tx.error());
    }
    for (const std::string& sha : lost) {
        if (auto r = write(*db_, db::Sql("DELETE FROM art_image WHERE sha256 = ?1"),
                           [&](Bind& b) { b.text(sha); });
            !r) {
            return r;
        }
    }
    if (auto c = tx->commit(); !c) {
        return from_db(c.error());
    }
    changed_ = true;
    return {};
}

// Wybrane pliki, których nie ma na dysku, do wolnych miejsc.
ClientResult<void> ArtSync::start_downloads() {
    look_for_files_ = false;
    auto s = db_->prepare(
        "SELECT c.target, c.kind, c.provider, c.ref FROM art_choice c LEFT JOIN art_image i "
        "ON i.provider = c.provider AND i.ref = c.ref WHERE c.animated = 0 AND (i.ref IS NULL OR "
        "(i.sha256 IS NULL AND i.retry_at <= ?1)) AND (c.manual = 1 OR NOT EXISTS(SELECT 1 FROM art_choice m "
        "WHERE m.target = c.target AND m.kind = c.kind AND m.animated = 0 AND m.manual = 1 AND m.provider "
        "NOT IN (SELECT value FROM json_each(?3)))) AND c.provider NOT IN (SELECT value FROM json_each(?3)) "
        "ORDER BY c.manual DESC LIMIT ?2");  // na wybór gracza ktoś patrzy, reszta może poczekać
    if (!s) {
        return from_db(s.error());
    }
    // Pliki w toku nadal są w wyniku, więc tyle wierszy wystarcza na wolne miejsca.
    Bind b{&*s};
    b.num(options_.now()).num(static_cast<std::int64_t>(options_.downloads));
    b.text(boost::json::serialize(boost::json::value_from(closed_)));
    if (!b.r) {
        return from_db(b.r.error());
    }
    for (bool any = false;; any = true) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            files_done_ = !any;
            return {};
        }
        const std::string provider = s->column_text(2);
        const std::string ref = s->column_text(3);
        if (downloads_.size() >= options_.downloads ||
            std::ranges::any_of(downloads_,
                                [&](const Download& d) { return d.provider == provider && d.ref == ref; })) {
            continue;
        }
        downloads_.push_back(
            {provider, ref, std::async(std::launch::async, [this, kind = s->column_text(1), provider, ref] {
                 return fetch(kind, provider, ref);
             })});
    }
}

// W wątku pobierania: bez bazy i bez zmiany stanu.
ArtSync::File ArtSync::fetch(const std::string& kind, const std::string& provider,
                             const std::string& ref) const {
    const auto known = api::parse<api::ArtProvider>(provider);
    const auto url = known ? art_url(*known, ref) : std::nullopt;
    if (!url) {
        return {};
    }
    net::PublicRequest request;
    request.url = *url;
    const auto res = options_.download(request);
    if (!res || res->result_int() == 429 || res->result_int() >= 500) {
        return {.unavailable = true, .bytes = {}};
    }
    if (res->result_int() == 401) {
        return {.refused = true, .bytes = {}};
    }
    if (res->result_int() != 200) {
        return {};
    }
    imgdec::DecodeRequest d;
    d.orig_max = kind == "cover" ? 930 : 2000;
    const std::string& body = res->body();
    auto img = options_.decode(std::span(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()),
                               d);  // NOLINT: bajty
    if (!img && img.error().code != imgdec::MediaErrc::invalid) {
        return {.unavailable = true,
                .bytes = {}};  // nie działa dekoder, a nie obraz: spróbuje następna runda
    }
    if (!img || img->variants.empty()) {
        return {};
    }
    return {.unavailable = false, .bytes = std::move(img->variants.front().bytes)};
}

ClientResult<void> ArtSync::save_file(const Download& d, const File& file) {
    look_for_files_ = true;
    if (file.refused) {
        closed_.insert(d.provider);  // bez zapamiętania braku: z kluczem plik pobierze się od razu
        return {};
    }
    if (file.unavailable) {
        closed_.insert(d.provider);  // jego pliki w następnej rundzie, pozostałe serwisy pracują dalej
        return {};
    }
    std::string sha;
    if (!file.bytes.empty()) {
        const std::string_view out(reinterpret_cast<const char*>(file.bytes.data()),
                                   file.bytes.size());  // NOLINT: bajty
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        // Nazwa z zapisanej treści: ta sama grafika wybrana dla dwóch gier to jeden plik.
        sha = crypto::to_hex(crypto::sha256(out));
        if (!write_atomic(dir_ / sha, out)) {
            return fail(ClientErrc::storage, "zapis pliku nie powiódł się");
        }
        ++downloaded_;
    }
    files_ = std::min(files_ + 1, files_total_);
    const std::int64_t retry = options_.now() + kDownloadAgain;
    auto saved = write(*db_,
                       db::Sql("INSERT OR REPLACE INTO art_image(provider, ref, sha256, retry_at) "
                               "VALUES(?1, ?2, nullif(?3, ''), ?4)"),
                       [&](Bind& b) { b.text(d.provider).text(d.ref).text(sha).num(retry); });
    changed_ = changed_ || (saved && !sha.empty());
    return saved;
}

ClientResult<void> ArtSync::mark_searched(const Job& job, std::int64_t again) {
    return write(*db_,
                 db::Sql("INSERT OR REPLACE INTO art_search(target, provider, provider_game, title, "
                         "retry_at) VALUES(?1, ?2, nullif(?3, ''), ?4, ?5)"),
                 [&](Bind& b) {
                     b.text(job.target).text(api::to_string(options_.providers[job.provider].provider));
                     b.text(job.id.value_or("")).text(job.game.title).num(options_.now() + again);
                 });
}

void ArtSync::keep_later(Pauses& known, const Pauses& more) {
    for (const auto& [provider, until] : more) {
        auto& kept = known[provider];
        kept = std::max(kept, until);
    }
}

// Następne zapytanie o grę; to, o co niedawno pytano, i wyłączeni dostawcy są pomijani.
bool ArtSync::busy(const Job& job) {
    return job.identified.valid() || job.page.valid();
}

// Serwis z odstępem i tak odpowiada po kolei: więcej zapytań tylko zajęłoby miejsca innym serwisom.
bool ArtSync::full(std::size_t provider) const {
    return options_.providers[provider].interval.count() > 0 &&
           std::ranges::count_if(asking_, [&](const Job& j) { return j.provider == provider && busy(j); }) >=
               2;
}

void ArtSync::count() {
    if (++finished_ % kPushEvery == 0) {
        std::ignore = push();  // zajęty serwer nie przerywa szukania: wybory czekają w bazie
    }
}

ClientResult<bool> ArtSync::ask(Job& job) {
    const auto next_provider = [&job] {
        ++job.provider;
        job.id.reset();
        job.kind = 0;
    };
    while (job.provider < options_.providers.size()) {
        if (job.provider > 0 && !std::ranges::contains(job.missing, MediaKind::cover)) {
            return false;  // okładka jest: następny tytuł
        }
        const ArtProviderClient* p = &options_.providers[job.provider];
        if (off_[job.provider]) {
            next_provider();
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        const bool wait = now < free_at_[job.provider] || full(job.provider);
        if (job.id) {
            if (job.kind < job.missing.size()) {
                if (!p->offers(job.missing[job.kind])) {
                    ++job.kind;
                    continue;
                }
                if (wait) {
                    return true;
                }
                free_at_[job.provider] = now + p->interval;
                job.page = std::async(std::launch::async, [p, id = *job.id, kind = job.missing[job.kind]] {
                    return p->art(id, {.kind = kind});
                });
                return true;
            }
            if (auto r = mark_searched(job, kSearchAgain); !r) {
                return std::unexpected(std::move(r.error()));
            }
            next_provider();
            continue;
        }
        if (job.missing.empty()) {
            return false;
        }
        if (std::ranges::none_of(job.missing, [&](MediaKind k) { return p->offers(k); })) {
            next_provider();
            continue;
        }
        if (p->extra && !job.extra) {
            job.extra = true;
            ++extra_;
            count();
        }
        if (wait) {
            return true;
        }
        auto s = db_->prepare(
            "SELECT 1 FROM art_search WHERE target = ?1 AND provider = ?2 AND title = ?3 AND retry_at > ?4");
        if (!s) {
            return from_db(s.error());
        }
        Bind b{&*s};
        b.text(job.target).text(api::to_string(p->provider)).text(job.game.title).num(options_.now());
        auto row = b.r ? s->step() : db::DbResult<bool>(std::unexpected(b.r.error()));
        if (!row) {
            return from_db(row.error());
        }
        if (*row) {
            next_provider();
            continue;
        }
        if (const auto m = matches_.find({job.target, p->provider}); m != matches_.end()) {
            job.id = m->second.id;
            continue;
        }
        free_at_[job.provider] = now + p->interval;
        job.identified =
            std::async(std::launch::async, [p, game = job.game] { return identify_game(*p, game); });
        return true;
    }
    return false;
}

// Odpowiedź na zapytanie; następne wysyła `ask`.
ClientResult<ArtSync::Progress> ArtSync::take(Job& job) {
    // Limit: to samo zapytanie po przerwie, inni dostawcy pracują dalej. Odrzucony klucz albo awaria: reszta
    // rundy bez tego dostawcy.
    const auto stopped = [&](const ArtFail& f) -> ClientResult<Progress> {
        Progress out;
        if (f.why == ArtFail::Why::limited) {
            free_at_[job.provider] =
                std::max(free_at_[job.provider], std::chrono::steady_clock::now() + f.retry_after);
            options_.pauses[options_.providers[job.provider].provider] = free_at_[job.provider];
        } else if (!off_[job.provider]) {
            off_[job.provider] = true;
            if (f.why == ArtFail::Why::rejected) {
                out.rejected = options_.providers[job.provider].provider;
            } else {
                // Gra, na której serwis stale zwraca błąd, nie może co godzinę zatrzymywać całej kolejki.
                job.id.reset();
                if (auto r = mark_searched(job, kDownloadAgain); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
        }
        return out;
    };
    if (job.identified.valid()) {
        auto id = job.identified.get();
        if (!id) {
            return stopped(id.error());
        }
        if (*id) {
            job.id = std::move(*id);
            return Progress{};
        }
        if (auto r = mark_searched(job, kSearchAgain); !r) {
            return std::unexpected(std::move(r.error()));
        }
        ++job.provider;
        return Progress{};
    }
    const auto refs = job.page.get();
    if (!refs) {
        return stopped(refs.error());
    }
    const api::ArtProvider provider = options_.providers[job.provider].provider;
    const bool logo = job.missing[job.kind] == MediaKind::logo;
    const auto usable = std::ranges::find_if(refs->items, [&](const ArtItem& i) {
        return (i.latin || !logo) && art_url(provider, i.ref).has_value();
    });
    if (usable == refs->items.end()) {
        ++job.kind;
        return Progress{};
    }
    if (auto r = save_found(*db_, {job.target, job.missing[job.kind], false, provider, usable->ref, false});
        !r) {
        return std::unexpected(std::move(r.error()));
    }
    changed_ = true;
    files_done_ = false;
    look_for_files_ = true;
    job.missing.erase(job.missing.begin() + static_cast<std::ptrdiff_t>(job.kind));
    return Progress{};
}

namespace {

template <class T>
bool ready(const std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

}  // namespace

bool ArtSync::answered() const {
    return std::ranges::any_of(downloads_, [](const Download& d) { return ready(d.file); }) ||
           std::ranges::any_of(asking_, [](const Job& j) { return ready(j.identified) || ready(j.page); });
}

ClientResult<ArtSync::Progress> ArtSync::next() {
    if (look_for_files_ && !files_done_) {
        if (auto r = start_downloads(); !r) {
            return std::unexpected(std::move(r.error()));
        }
        if (files_done_) {
            files_ = files_total_;
        }
    }
    // Gra czekająca na zajętego dostawcę odkłada się do `waiting_`, a jej miejsce bierze następna.
    const auto idle = [this](std::size_t p) {
        return !waiting_[p].empty() && std::chrono::steady_clock::now() >= free_at_[p] && !full(p);
    };
    auto running = static_cast<std::size_t>(std::ranges::count_if(asking_, &ArtSync::busy));
    for (auto job = asking_.begin(); running < options_.searches;) {
        if (job == asking_.end()) {
            const auto free = std::views::iota(std::size_t{0}, waiting_.size());
            if (const auto p = std::ranges::find_if(free, idle); p != free.end()) {
                asking_.splice(job, waiting_[*p], waiting_[*p].begin());
                --job;
            } else if (at_ < queue_.size()) {
                job = asking_.insert(job, std::move(queue_[at_++]));
            } else {
                break;
            }
        }
        if (!busy(*job)) {
            const auto more = ask(*job);
            if (!more) {
                return std::unexpected(more.error());
            }
            if (!*more) {
                if (job->extra) {
                    ++extra_done_;
                } else {
                    count();
                }
                job = asking_.erase(job);
                continue;
            }
            if (!busy(*job)) {
                auto& waiting = waiting_[job->provider];
                waiting.splice(waiting.end(), asking_, job++);
                continue;
            }
            ++running;
        }
        ++job;
    }
    const bool waits = std::ranges::any_of(waiting_, [](const auto& jobs) { return !jobs.empty(); });
    if (asking_.empty() && downloads_.empty() && !waits) {
        if (at_ < queue_.size() || !files_done_) {
            return Progress{};
        }
        if (auto r = push(); !r) {
            return std::unexpected(std::move(r.error()));
        }
        return Progress{.done = true};
    }

    if (running == 0 && downloads_.empty()) {
        auto first = std::chrono::steady_clock::time_point::max();
        for (std::size_t p = 0; p < waiting_.size(); ++p) {
            first = waiting_[p].empty() ? first : std::min(first, free_at_[p]);
        }
        const auto left = first - std::chrono::steady_clock::now();
        if (left > std::chrono::seconds(1)) {
            // Tę przerwę robi wywołujący; dłuższa innego serwisu trwa dalej.
            std::ranges::replace_if(
                free_at_, [&](const auto& t) { return t <= first; }, std::chrono::steady_clock::time_point{});
            return Progress{.wait = std::chrono::ceil<std::chrono::seconds>(left)};
        }
    }

    // Krótko: ten sam wątek obsługuje też polecenia gracza.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (!answered() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    for (auto d = downloads_.begin(); d != downloads_.end();) {
        if (!ready(d->file)) {
            ++d;
            continue;
        }
        const File file = d->file.get();
        if (auto r = save_file(*d, file); !r) {
            return std::unexpected(std::move(r.error()));
        }
        d = downloads_.erase(d);
    }
    Progress out;
    for (auto job = asking_.begin(); job != asking_.end();) {
        if (!ready(job->identified) && !ready(job->page)) {
            ++job;
            continue;
        }
        const auto p = take(*job);
        if (!p) {
            return std::unexpected(p.error());
        }
        if (p->rejected) {
            out.rejected = p->rejected;
        }
        ++job;
    }
    return out;
}

ClientResult<std::map<std::string, ArtSync::Picture>> ArtSync::pictures(db::Database& db, MediaKind kind) {
    auto s = db.prepare(
        "SELECT c.target, COALESCE(i.sha256, c.displayed_sha256), c.manual FROM art_choice c "
        "LEFT JOIN art_image i ON i.provider = c.provider AND i.ref = c.ref WHERE c.kind = ?1 "
        "AND c.animated = 0 AND COALESCE(i.sha256, c.displayed_sha256) IS NOT NULL ORDER BY c.manual");
    if (!s) {
        return from_db(s.error());
    }
    if (auto b = s->bind_text(1, api::to_string(kind)); !b) {
        return from_db(b.error());
    }
    std::map<std::string, Picture> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        out.insert_or_assign(s->column_text(0),
                             Picture{s->column_text(1), s->column_int(2) == 1});  // ręczny na końcu
    }
}

ClientResult<std::vector<ArtSync::Own>> ArtSync::own(db::Database& db) {
    auto s = db.prepare(
        "SELECT target, kind, provider, ref, animated FROM art_choice WHERE manual = 1 AND (animated = 1 OR "
        "kind = 'hero') ORDER BY target, kind, animated");
    if (!s) {
        return from_db(s.error());
    }
    std::vector<Own> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        const auto kind = api::parse<MediaKind>(s->column_text(1));
        const auto provider = api::parse<api::ArtProvider>(s->column_text(2));
        if (kind && provider) {
            out.push_back({s->column_text(0), *kind, *provider, s->column_text(3), s->column_int(4) != 0});
        }
    }
}

}  // namespace es::cli::app
