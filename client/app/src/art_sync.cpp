#include "es/cli/app/art_sync.hpp"

#include "db_write.hpp"

#include "es/api/dto.hpp"
#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <cstring>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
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
    return write(
        db,
        db::Sql("INSERT OR REPLACE INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
                "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)"),
        [&](Bind& b) {
            b.text(c.target).text(api::to_string(c.kind)).num(c.animated).num(c.manual);
            b.text(api::to_string(*c.provider)).text(c.ref).num(pending);
        });
}

}  // namespace

bool replaces_store(std::string_view target, MediaKind kind) {
    return (kind == MediaKind::logo || kind == MediaKind::hero) && target.starts_with("gog:");
}

ClientResult<void> ArtSync::choose(Session& session, db::Database& db, const api::ArtChoice& choice) {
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
        for (const api::ArtChoice& c : report.items) {
            if (auto r = save_choice(*db_, c, false); !r) {
                return r;
            }
        }
    }
}

ClientResult<bool> ArtSync::begin() {
    queue_.clear();
    at_ = downloaded_ = files_ = files_total_ = 0;
    files_done_ = files_blocked_ = false;
    if (auto r = check_files(); !r) {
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
                ++asked[known->column_text(0) + '\n' + known->column_text(2)];
            }
        }
        auto s = db_->prepare(
            "SELECT l.game_id, l.title, l.year, "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'cover') OR "
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'cover' AND "
            "c.animated = 0), "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'background'), "
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'hero' AND c.animated "
            "= 0), "
            "EXISTS(SELECT 1 FROM images i WHERE i.game_id = l.game_id AND i.kind = 'logo'), "
            "EXISTS(SELECT 1 FROM art_choice c WHERE c.target = l.game_id AND c.kind = 'logo' AND c.animated "
            "= 0) "
            "FROM library l ORDER BY l.sort_title");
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
            if (const auto n = asked.find(job.target + '\n' + job.game.title);
                n != asked.end() && n->second == options_.providers.size()) {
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
            std::error_code ec;
            if (std::string sha = s->column_text(0); !std::filesystem::exists(dir_ / sha, ec)) {
                lost.push_back(std::move(sha));
            }
        }
    }
    for (const std::string& sha : lost) {
        if (auto r = write(*db_, db::Sql("DELETE FROM art_image WHERE sha256 = ?1"),
                           [&](Bind& b) { b.text(sha); });
            !r) {
            return r;
        }
    }
    return {};
}

// Jeden wybrany plik, którego nie ma na dysku; false = wszystkie są.
ClientResult<bool> ArtSync::download_one() {
    const std::int64_t now = options_.now();
    auto s = db_->prepare(
        "SELECT c.target, c.kind, c.provider, c.ref FROM art_choice c LEFT JOIN art_image i "
        "ON i.provider = c.provider AND i.ref = c.ref WHERE c.animated = 0 AND (i.ref IS NULL OR "
        "(i.sha256 IS NULL AND i.retry_at <= ?1)) AND (c.manual = 1 OR NOT EXISTS(SELECT 1 FROM art_choice m "
        "WHERE m.target = c.target AND m.kind = c.kind AND m.animated = 0 AND m.manual = 1)) "
        "ORDER BY c.manual DESC LIMIT 1");  // na wybór gracza ktoś patrzy, reszta może poczekać
    if (!s) {
        return from_db(s.error());
    }
    if (auto b = s->bind_int(1, now); !b) {
        return from_db(b.error());
    }
    auto row = s->step();
    if (!row) {
        return from_db(row.error());
    }
    if (!*row) {
        return false;
    }
    const std::string kind = s->column_text(1);
    const std::string provider = s->column_text(2);
    const std::string ref = s->column_text(3);
    std::string sha;
    const auto known = api::parse<api::ArtProvider>(provider);
    if (const auto url = known ? art_url(*known, ref) : std::nullopt) {
        net::PublicRequest request;
        request.url = *url;
        const auto res = options_.download(request);
        if (!res || res->result_int() == 429 || res->result_int() >= 500) {
            files_blocked_ = true;  // awaria serwisu, nie pliku: reszta w następnej rundzie
            return false;
        }
        if (res->result_int() == 200) {
            imgdec::DecodeRequest d;
            d.orig_max = kind == "cover" ? 930 : 2000;
            const std::string& body = res->body();
            const auto img =
                options_.decode(std::span(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()),
                                d);  // NOLINT: bajty
            if (img && !img->variants.empty()) {
                const auto& bytes = img->variants.front().bytes;
                const std::string_view out(reinterpret_cast<const char*>(bytes.data()),
                                           bytes.size());  // NOLINT: bajty
                std::error_code ec;
                std::filesystem::create_directories(dir_, ec);
                // Nazwa z zapisanej treści: ta sama grafika wybrana dla dwóch gier to jeden plik.
                const std::string name = crypto::to_hex(crypto::sha256(out));
                if (!write_atomic(dir_ / name, out)) {
                    return fail(ClientErrc::storage, "zapis pliku nie powiódł się");
                }
                sha = name;
            }
        }
    }
    if (!sha.empty()) {
        ++downloaded_;
    }
    const std::int64_t retry = now + kDownloadAgain;
    auto saved = write(*db_,
                       db::Sql("INSERT OR REPLACE INTO art_image(provider, ref, sha256, retry_at) "
                               "VALUES(?1, ?2, nullif(?3, ''), ?4)"),
                       [&](Bind& b) { b.text(provider).text(ref).text(sha).num(retry); });
    if (!saved) {
        return std::unexpected(std::move(saved.error()));
    }
    return true;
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

ClientResult<ArtSync::Progress> ArtSync::search(Job& job) {
    // Limit: ten sam krok po przerwie. Odrzucony klucz albo awaria: reszta kolejki bez tego dostawcy.
    const auto stopped = [&](const ArtFail& f) -> ClientResult<Progress> {
        Progress out;
        if (f.why == ArtFail::Why::limited) {
            out.wait = f.retry_after;
            return out;
        }
        if (f.why == ArtFail::Why::rejected) {
            out.rejected = options_.providers[job.provider].provider;
        } else {
            // Gra, na której serwis stale zwraca błąd, nie może co godzinę zatrzymywać całej kolejki.
            job.id.reset();
            if (auto r = mark_searched(job, kDownloadAgain); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
        options_.providers.erase(options_.providers.begin() + static_cast<std::ptrdiff_t>(job.provider));
        job.id.reset();
        job.kind = 0;
        if (options_.providers.empty()) {
            at_ = queue_.size();
        } else if (job.provider >= options_.providers.size()) {
            ++at_;
        }
        return out;
    };
    const auto next_provider = [&]() -> ClientResult<Progress> {
        ++job.provider;
        job.id.reset();
        job.kind = 0;
        if (job.provider >= options_.providers.size() || job.missing.empty()) {
            ++at_;
        }
        return Progress{};
    };
    const ArtProviderClient& p = options_.providers[job.provider];
    if (!job.id) {
        auto s = db_->prepare(
            "SELECT 1 FROM art_search WHERE target = ?1 AND provider = ?2 AND title = ?3 AND retry_at > ?4");
        if (!s) {
            return from_db(s.error());
        }
        Bind b{&*s};
        b.text(job.target).text(api::to_string(p.provider)).text(job.game.title).num(options_.now());
        auto row = b.r ? s->step() : db::DbResult<bool>(std::unexpected(b.r.error()));
        if (!row) {
            return from_db(row.error());
        }
        if (*row) {
            return next_provider();  // niedawno pytany: bez zapytania
        }
        auto id = identify_game(p, job.game);
        if (!id) {
            return stopped(id.error());
        }
        if (!*id) {
            if (auto r = mark_searched(job, kSearchAgain); !r) {
                return std::unexpected(std::move(r.error()));
            }
            return next_provider();
        }
        job.id = std::move(*id);
        return Progress{};
    }
    if (job.kind < job.missing.size()) {
        const MediaKind kind = job.missing[job.kind];
        auto refs = p.art(*job.id, {.kind = kind});
        if (!refs) {
            return stopped(refs.error());
        }
        const auto usable = std::ranges::find_if(
            refs->items, [&](const ArtItem& i) { return art_url(p.provider, i.ref).has_value(); });
        if (usable == refs->items.end()) {
            ++job.kind;
            return Progress{};
        }
        if (auto r = save_choice(*db_, {job.target, kind, false, p.provider, usable->ref, false}, true); !r) {
            return std::unexpected(std::move(r.error()));
        }
        files_done_ = false;
        job.missing.erase(job.missing.begin() + static_cast<std::ptrdiff_t>(job.kind));
        return Progress{};
    }
    if (auto r = mark_searched(job, kSearchAgain); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return next_provider();
}

ClientResult<ArtSync::Progress> ArtSync::next() {
    if (!files_done_ && !files_blocked_) {
        auto more = download_one();
        if (!more) {
            return std::unexpected(std::move(more.error()));
        }
        files_done_ = !*more;
        files_ = files_done_ ? files_total_ : std::min(files_ + 1, files_total_);
        return Progress{};
    }
    if (at_ < queue_.size()) {
        const std::size_t before = at_;
        auto p = search(queue_[at_]);
        if (p && at_ != before && at_ % kPushEvery == 0) {
            std::ignore =
                push();  // zajęty serwer nie przerywa szukania: wybory czekają w bazie na następny zapis
        }
        return p;
    }
    if (auto r = push(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return Progress{.done = true};
}

ClientResult<std::map<std::string, ArtSync::Picture>> ArtSync::pictures(db::Database& db, MediaKind kind) {
    auto s = db.prepare(
        "SELECT c.target, i.sha256, c.manual FROM art_choice c JOIN art_image i ON i.provider = c.provider "
        "AND i.ref = c.ref WHERE c.kind = ?1 AND c.animated = 0 AND i.sha256 IS NOT NULL ORDER BY c.manual");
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
                             Picture{s->column_text(1), s->column_int(2) != 0});  // ręczny na końcu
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
