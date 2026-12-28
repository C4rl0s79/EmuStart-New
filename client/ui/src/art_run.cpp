#include "es/ui/art_run.hpp"

#include "es/cli/app/art_provider.hpp"
#include "es/cli/app/art_sources.hpp"

#include <QDateTime>

#include <span>
#include <utility>

namespace es::ui {

namespace app = cli::app;

ArtRun::ArtRun(app::Session& session, db::Database& db, const storage::SecretStore* keys,
               const std::filesystem::path& data, const std::filesystem::path& decoder,
               app::ArtSync::Pauses pauses) {
    constexpr std::size_t kSearches = 12;
    constexpr std::size_t kDownloads = 6;
    const auto client = [](std::vector<std::string> hosts, std::chrono::seconds timeout, std::size_t max,
                           std::size_t connections) {
        net::PublicHttpsOptions o;
        o.max_connections = connections;
        o.allowed_hosts = std::move(hosts);
        o.timeout = timeout;
        o.max_response_bytes = max;
        o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
        o.total_timeout = 3 * timeout;
        o.min_interval = std::chrono::milliseconds(100);
        return std::make_unique<net::PublicHttpsClient>(std::move(o));
    };
    api_ = client(app::art_key_hosts(), std::chrono::seconds(10), std::size_t{16} << 20U, kSearches);
    files_ = client(app::art_file_hosts(), std::chrono::seconds(20), std::size_t{32} << 20U, kDownloads);
    const auto send = [this](net::PublicHttpsClient& http,
                             const net::PublicRequest& q) -> net::NetResult<net::Response> {
        if (stopped_) {
            return std::unexpected(net::NetError{});
        }
        return http.send(q);
    };
    app::ArtSync::Options o;
    o.searches = kSearches;
    o.downloads = kDownloads;
    o.pauses = std::move(pauses);
    o.providers = app::art_providers(
        keys, [this, send](const net::PublicRequest& q) { return send(*api_, q); }, data / "libretro", 100);
    o.download = app::art_files(
        keys, [this, send](const net::PublicRequest& q) { return send(*api_, q); },
        [this, send](const net::PublicRequest& q) { return send(*files_, q); });
    o.decode = [decoder](std::span<const std::uint8_t> bytes, const imgdec::DecodeRequest& request) {
        return imgdec::ImageDecoder(decoder).decode(bytes, request);
    };
    o.now = [] { return QDateTime::currentMSecsSinceEpoch(); };
    art_.emplace(session, db, data / "images", std::move(o));
}

void ArtRun::stop() {
    stopped_ = true;
    api_->cancel();
    files_->cancel();
}

ArtRun::Step ArtRun::step() {
    Step s;
    if (stopped_) {
        s.nothing = s.over = true;
        return s;
    }
    if (!std::exchange(begun_, true)) {
        const auto work = art_->begin();
        s.changed = art_->take_changes();
        s.nothing = s.over = !work || !*work;
        if (!work) {
            s.error = work.error().message;
        }
        if (s.nothing) {
            return s;
        }
    }
    s.before = art_->downloaded();
    const auto p = art_->next();
    s.changed = art_->take_changes() || s.changed;
    if (p) {
        s.rejected = p->rejected;
        s.wait = p->wait;
    } else {
        s.error = p.error().message;
    }
    s.over = !p || p->done;
    s.settled = art_->files_settled();
    s.pauses = art_->pauses();
    s.extras = art_->extras();
    s.downloaded = art_->downloaded();
    s.position = art_->position();
    s.total = art_->total();
    return s;
}

SeriesRun::SeriesRun(app::Session& session, db::Database& db, const storage::SecretStore* keys) {
    net::PublicHttpsOptions o;
    o.allowed_hosts = {"id.twitch.tv", "api.igdb.com", std::string(app::kWikidataHost)};
    o.timeout = std::chrono::seconds(20);
    o.total_timeout = std::chrono::seconds(30);
    o.max_response_bytes = std::size_t{16} << 20U;
    o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
    http_ = std::make_unique<net::PublicHttpsClient>(std::move(o));
    const app::ArtSend send = [this](const net::PublicRequest& q) -> net::NetResult<net::Response> {
        if (stopped_) {
            return std::unexpected(net::NetError{});
        }
        return http_->send(q);
    };
    app::IgdbQuery query;
    if (keys != nullptr) {
        if (const auto key = keys->get(app::art_key_name(api::ArtProvider::igdb))) {
            query = app::igdb(*key, send);
        }
    }
    series_.emplace(session, db, static_cast<bool>(query),
                    [] { return QDateTime::currentMSecsSinceEpoch(); });
    ask_ = [query, send](const std::vector<app::SeriesGame>& games) {
        return app::recognise_series(query, send, games);
    };
}

SeriesRun::~SeriesRun() {
    stop();
    if (result_.valid()) {
        result_.wait();  // korzysta z pól tego obiektu
    }
}

void SeriesRun::stop() {
    stopped_ = true;
    http_->cancel();
}

SeriesRun::Step SeriesRun::step() {
    Step s;
    if (stopped_) {
        s.nothing = s.over = true;
        return s;
    }
    advance(s);
    s.waiting = series_->waiting();
    s.position = series_->position();
    s.total = series_->total();
    return s;
}

void SeriesRun::advance(Step& s) {
    if (!std::exchange(begun_, true)) {
        const auto work = series_->begin();
        s.groups = true;  // `begin` odbiera też serie z innych urządzeń
        s.nothing = s.over = !work || !*work;
        if (!work) {
            s.errors.push_back(work.error().message);
        }
        if (s.nothing) {
            return;
        }
    }
    if (result_.valid()) {
        if (result_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        const app::SeriesResult found = result_.get();
        if (found) {
            const auto saved = series_->save(*found);
            s.groups = saved.has_value();
            s.over = !saved;
            if (!saved) {
                s.errors.push_back(saved.error().message);
            }
        } else if (found.error().why == app::ArtFail::Why::rejected) {
            s.over = s.rejected = true;
        } else {
            s.errors.emplace_back("serie gier: IGDB nie odpowiada");
            s.over = !series_->skip();
        }
        if (s.over) {
            return;  // reszta za godzinę
        }
    }
    auto games = series_->batch();
    if (games.empty()) {
        s.over = true;
        return;
    }
    result_ = std::async(std::launch::async, ask_, std::move(games));
}

}  // namespace es::ui
