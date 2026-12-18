#include "es/srv/main/server.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/common/version.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"
#include "es/srv/admin_ipc/pipe.hpp"
#include "es/srv/app/admin.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/app/games.hpp"
#include "es/srv/app/gc.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/app/library.hpp"
#include "es/srv/app/media.hpp"
#include "es/srv/app/packages.hpp"
#include "es/srv/app/password.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/dat_index.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/gog/gog_library.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/gog_adopt/gog_adopt.hpp"
#include "es/srv/http/admin.hpp"
#include "es/srv/http/events.hpp"
#include "es/srv/http/http.hpp"
#include "es/srv/http/tls_server.hpp"
#include "es/srv/infra/account_store.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/image_decoder.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/secret_store.hpp"

#include <boost/asio/ip/address.hpp>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace es::srv::main {

namespace {

// `es-imgdec.exe` obok `es-server.exe` (kopiowany przy budowaniu); brak → grafiki GOG nie są pobierane.
std::filesystem::path imgdec_exe() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return std::filesystem::path(buf).parent_path() / "es-imgdec.exe";
#else
    return {};
#endif
}

namespace infra = es::srv::infra;
namespace app = es::srv::app;
namespace http = es::srv::http;
using std::chrono::milliseconds;

// Obsługa zadania: priorytet tła tylko bez blokady bazy (`DbLock::BackgroundJob`, ADR 0016).
struct InBackground {
    app::JobHandler handler;

    app::JobStep operator()(app::JobContext& ctx) const {
        const app::DbLock::BackgroundJob job;
        return handler(ctx);
    }
};

constexpr std::int64_t kGcIntervalMs = 24LL * 60 * 60 * 1000;
constexpr std::ptrdiff_t kConcurrentHashes = 2;

std::int64_t system_now() {
    return std::chrono::duration_cast<milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// `server_id` serwera: tworzony raz (16 bajtów z CSPRNG), potem stały (pin klienta wiąże się z nim w
// `/info`).
std::expected<std::string, std::string> load_or_create_server_id(infra::Database& db) {
    auto sel = db.prepare("SELECT value FROM settings WHERE key = 'server.id'");
    if (!sel) {
        return std::unexpected("baza: " + sel.error().message);
    }
    auto row = sel->step();
    if (!row) {
        return std::unexpected("baza: " + row.error().message);
    }
    if (*row && !sel->column_is_null(0)) {
        return sel->column_text(0);
    }
    auto bytes = crypto::random_bytes(16);
    if (!bytes) {
        return std::unexpected(std::string("CSPRNG niedostępny"));
    }
    std::string id = crypto::to_hex(*bytes);
    auto ins = db.prepare("INSERT INTO settings(key, value) VALUES('server.id', ?1)");
    if (!ins || !ins->bind_text(1, id) || !ins->step()) {
        return std::unexpected(std::string("baza: zapis server.id"));
    }
    return id;
}

infra::CertSubject subject_of(const ServerConfig& cfg) {
    infra::CertSubject s;
    for (const std::string& h : cfg.hosts) {
        boost::system::error_code ec;
        (void)boost::asio::ip::make_address(h, ec);
        (ec ? s.dns_names : s.ip_addresses).push_back(h);
    }
    return s;
}

http::Listener listener_of(const ListenAddress& a, api::NetworkZone zone) {
    return {boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address(a.address), a.port), zone};
}

// Kanał panelu lokalnego jako odbiorca hubu: ramki czekają w kolejce wątku instancji pipe (events.md §4,
// odbiorca „panel”).
class PanelSink final : public http::EventSink {
public:
    void deliver(http::QueuedFrame frame, std::int64_t /*current_rev*/) override {
        const std::lock_guard lock(mu_);
        // AUD-03: przy pełnej kolejce najpierw wyrzucamy najstarszą ramkę postępu (`job_progress`),
        // zachowując ramki końcowe i pozostałe zdarzenia.
        if (frames_.size() >= kMaxFrames) {
            const auto it = std::ranges::find_if(
                frames_, [](const http::QueuedFrame& f) { return f.type == api::EventType::job_progress; });
            if (it != frames_.end()) {
                frames_.erase(it);
            } else {
                frames_.pop_front();
            }
        }
        frames_.push_back(std::move(frame));
        cv_.notify_one();
    }
    void close(std::uint16_t /*code*/, std::optional<http::QueuedFrame> /*last*/) override {
        const std::lock_guard lock(mu_);
        closed_ = true;
        cv_.notify_one();
    }
    // Czeka do `timeout` na ramki; false = hub zamknął kanał.
    bool take(std::deque<http::QueuedFrame>& out, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mu_);
        cv_.wait_for(lock, timeout, [this] { return closed_ || !frames_.empty(); });
        out.swap(frames_);
        return !closed_;
    }

private:
    static constexpr std::size_t kMaxFrames = 1024;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<http::QueuedFrame> frames_;
    bool closed_ = false;
};

void serve_panel(http::EventHub& hub, admin_ipc::EventsChannel& channel,
                 const std::function<app::UnixMs()>& now) {
    auto sink = std::make_shared<PanelSink>();
    hub.join_panel(sink);
    std::int64_t seq = 0;
    auto next_ping = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    std::deque<http::QueuedFrame> frames;
    while (!channel.stopping()) {
        const bool open = sink->take(frames, std::chrono::milliseconds(250));
        bool ok = open;
        for (const http::QueuedFrame& f : frames) {
            ok = ok && channel.send(api::wrap_event(f.type, ++seq, *f.data));
        }
        frames.clear();
        if (ok && std::chrono::steady_clock::now() >= next_ping) {
            next_ping += std::chrono::seconds(30);
            ok = channel.send(api::to_json(api::EventFrame{++seq, api::PingEvent{now()}}));
        }
        if (!ok || !channel.poll()) {
            break;
        }
    }
    hub.leave(sink.get());
}

}  // namespace

// Kolejność pól = kolejność budowy (zależności) i odwrotna kolejność niszczenia.
struct Server::Impl {
    std::function<std::int64_t()> now;
    infra::Database db;
    infra::SecretStore secrets;
    infra::TlsMaterial tls;
    std::string server_id;
    infra::AccountStore accounts;
    std::unique_ptr<app::PasswordHasher> argon;
    std::unique_ptr<app::LimitedHasher> limited;
    std::unique_ptr<app::UnlockedHasher> hasher;
    std::unique_ptr<app::AuthService> auth;
    infra::LibraryStore library_store;
    app::LibraryService library;
    infra::GameStore game_store;
    infra::MediaStore media_store;
    app::GameService games;
    app::MediaService media;
    infra::ContentStore content;
    app::PackageService packages;
    infra::JobStore jobs;
    app::JobExecutor executor;
    app::Scheduler scheduler;
    std::unique_ptr<http::Dispatcher> dispatcher;
    std::unique_ptr<http::EventHub> hub;
    // GOG (ADR 0001): klient HTTPS z allowlistą hostów GOG i logowanie serwera.
    std::unique_ptr<net::PublicHttpsClient> gog_http;
    std::unique_ptr<gog::GogAuth> gog_auth;
    std::unique_ptr<gog::GogApi> gog_api;
    std::unique_ptr<gog::GogSync> gog_sync;
    std::unique_ptr<net::PublicHttpsClient> gog_cdn;  // CDN GOG: bez limitu tempa na host, bez tokenu
    std::unique_ptr<gog::GogIngest> gog_ingest;
    std::unique_ptr<net::PublicHttpsClient> gog_images;  // grafiki GOG (5b-6): tylko images.gog-statics.com
    std::unique_ptr<infra::ImageDecoder> imgdec;
    std::unique_ptr<gog::GogLibrary> gog_library;  // gra GOG w bibliotece i opisy (5a-9)
    std::unique_ptr<gog_adopt::GogAdopt> adopt;    // przejęcie archiwum GogGui (5b-2)
    std::unique_ptr<gog::GogVerify> gog_verify;    // weryfikacja magazynu GOG w tle (5b-4a)
    std::unique_ptr<http::TlsServer> server;
    // Panel lokalny (ADR 0019): powstaje po nasłuchu TLS, bo `enroll_uri` potrzebuje rzeczywistego portu.
    std::unique_ptr<app::AdminService> admin;
    std::unique_ptr<http::AdminDispatcher> admin_dispatcher;
    std::unique_ptr<admin_ipc::PipeServer> pipe;

    milliseconds job_tick;
    std::atomic<std::uint64_t> job_steps{0};
    std::mutex wake_mu;
    std::condition_variable_any wake;
    std::jthread job_thread;

    Impl(const ServerConfig& cfg, const ServerOptions& opt, infra::Database database, infra::SecretStore sec,
         infra::TlsMaterial material, std::string id)
        : now(opt.now ? opt.now : std::function<std::int64_t()>(system_now)),
          db(std::move(database)),
          secrets(std::move(sec)),
          tls(std::move(material)),
          server_id(std::move(id)),
          accounts(db),
          argon(std::make_unique<app::Argon2Hasher>(opt.test_hashing ? app::Argon2Params::minimum()
                                                                     : app::Argon2Params::moderate())),
          limited(std::make_unique<app::LimitedHasher>(*argon, kConcurrentHashes)),
          hasher(std::make_unique<app::UnlockedHasher>(*limited)),
          library_store(db),
          library(library_store),
          game_store(db),
          media_store(cfg.data_dir / "media", db),
          games(library_store, game_store, media_store, app::GameConfig{}, [this] { return now(); }),
          media(media_store),
          content(cfg.data_dir / "store", db),
          packages(content),
          jobs(db),
          executor(jobs),
          scheduler(
              jobs,
              opt.schedule_maintenance
                  ? std::vector<app::ScheduleEntry>{{api::ServerJobKind::gc, "", kGcIntervalMs, 0},
                                                    {api::ServerJobKind::gog_verify, "", kGcIntervalMs, 0}}
                  : std::vector<app::ScheduleEntry>{},  // raz na dobę
              static_cast<std::uint64_t>(system_now())),
          job_tick(opt.job_tick) {
        app::AuthConfig auth_cfg;
        auth_cfg.server_id = server_id;
        auth_cfg.allow_public_enroll = cfg.allow_public_enroll;
        auth = std::make_unique<app::AuthService>(accounts, *hasher, auth_cfg, [this] { return now(); });
        executor.on(api::ServerJobKind::gc, InBackground{app::make_gc_handler(content, jobs)});
        dispatcher = std::make_unique<http::Dispatcher>(
            *auth, library, games, media, packages,
            http::ServerIdentity{server_id, cfg.name, std::string(common::kVersion), tls.spki_sha256,
                                 cfg.hosts},
            [this] { return now(); }, &db);
        hub = std::make_unique<http::EventHub>(*auth, library_store, http::EventHubOptions{},
                                               [this] { return now(); });
        hub->set_jobs(&jobs);  // postęp zadań dla panelu lokalnego
        net::PublicHttpsOptions gog_opt;
        gog_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
        gog_opt.min_interval = std::chrono::milliseconds{1000};  // T-51: 1 żądanie/s na host
        gog_http = std::make_unique<net::PublicHttpsClient>(std::move(gog_opt));
        gog_auth = std::make_unique<gog::GogAuth>(
            db, secrets, [this](const net::PublicRequest& r) { return gog_http->send(r); },
            [this] { return now(); });
        hub->set_gog([this] { return gog_auth->auth_required(); });
        gog_api = std::make_unique<gog::GogApi>(
            *gog_auth, [this](const net::PublicRequest& r) { return gog_http->send(r); });
        gog_sync = std::make_unique<gog::GogSync>(db, *gog_auth, *gog_api, jobs, [this] { return now(); });
        executor.on(api::ServerJobKind::gog_library_refresh,
                    InBackground{[this](app::JobContext& c) { return gog_sync->library_refresh(c); }});
        executor.on(api::ServerJobKind::gog_check,
                    InBackground{[this](app::JobContext& c) { return gog_sync->check(c); }});
        // Magazyn GOG (ADR 0016) `<server_data>/store/gog`; do przejęcia archiwum GogGui (5b) go nie ma, więc
        // nic nie jest pobierane (decyzja użytkownika 2026-12-08).
        content.set_gog_root(cfg.data_dir / "store" / "gog");
        net::PublicHttpsOptions cdn_opt;
        // Hosty CDN gier i ich DLC bywają osobne (np. `gog-cdn-fastly-cp77.gog.com` dla Cyberpunka); każdy
        // adres pochodzi z odpowiedzi `content-system.gog.com`. `gog-cdn.gcdn.co`: test live 2026-12-08.
        cdn_opt.allowed_hosts = {"*.gog.com", "gog-cdn.gcdn.co"};
        cdn_opt.max_response_bytes = std::size_t{64} << 20U;  // manifest depotu skompresowany, chunk ≤ 32 MiB
        cdn_opt.max_connections = gog::GogIngest::kParallel;
        cdn_opt.keep_alive = true;  // jedna gra: te same połączenia; inna gra: nowe (`connection_group`)
        gog_cdn = std::make_unique<net::PublicHttpsClient>(std::move(cdn_opt));
        gog_ingest = std::make_unique<gog::GogIngest>(
            db, *gog_api, content, [this](const net::PublicRequest& r) { return gog_cdn->send(r); },
            [this] { return now(); });
        gog_sync->set_ingest_ready([this] { return gog_ingest->ready(); });
        gog_sync->set_prepare_store([this] { return gog_ingest->prepare_store(); });
        gog_sync->set_content(&content);
        gog_library = std::make_unique<gog::GogLibrary>(db, *gog_api, games, [this] { return now(); });
        if (const auto exe = imgdec_exe(); !exe.empty() && std::filesystem::exists(exe)) {
            imgdec = std::make_unique<infra::ImageDecoder>(exe);
            net::PublicHttpsOptions img_opt;
            img_opt.allowed_hosts = {"images.gog-statics.com"};
            img_opt.max_response_bytes = std::size_t{16} << 20U;
            img_opt.min_interval = std::chrono::milliseconds{250};
            gog_images = std::make_unique<net::PublicHttpsClient>(std::move(img_opt));
            gog_library->set_media(gog::GogMedia{
                &media_store,
                [this](const std::string& url) -> gog::GogResult<std::string> {
                    net::PublicRequest req;
                    req.url = url;
                    auto res = app::DbLock::unlocked([&] { return gog_images->send(req); });
                    if (!res || res->result_int() != 200) {
                        return std::unexpected(api::ErrorCode::upstream_unavailable);
                    }
                    return std::string(res->body());
                },
                [this](std::span<const std::uint8_t> bytes) {
                    return app::DbLock::unlocked([&] {
                        return imgdec->decode(
                            bytes, infra::DecodeRequest{2000,
                                                        {api::MediaVariant::w256, api::MediaVariant::w512,
                                                         api::MediaVariant::w1024}});
                    });
                }});
        } else {
            std::cerr << "es-server: brak es-imgdec.exe obok es-server.exe — grafiki GOG nie są pobierane\n";
        }
        gog_sync->set_library(gog_library.get());
        gog_sync->set_cdn_transport([this](const net::PublicRequest& r) { return gog_cdn->send(r); });
        gog_sync->set_gog_root([this] { return content.gog_root(); });
        gog_ingest->set_library(gog_library.get());
        executor.on(api::ServerJobKind::gog_ingest,
                    InBackground{[this](app::JobContext& c) { return gog_ingest->ingest(c); }});
        adopt = std::make_unique<gog_adopt::GogAdopt>(
            db, jobs, gog_adopt::AdoptConfig{cfg.data_dir / "store" / "gog", server_id},
            [this] { return now(); });
        gog_ingest->set_gate([this] { return adopt->ingest_allowed(); });
        executor.on(api::ServerJobKind::gog_adopt,
                    InBackground{[this](app::JobContext& c) { return adopt->step(c); }});
        gog_verify = std::make_unique<gog::GogVerify>(db, content, jobs, [this] { return now(); });
        executor.on(api::ServerJobKind::gog_verify,
                    InBackground{[this](app::JobContext& c) { return gog_verify->step(c); }});
        executor.on(api::ServerJobKind::dat_load,
                    InBackground{[this, data_dir = cfg.data_dir](app::JobContext& c) -> app::JobStep {
                        const std::filesystem::path dir = common::path_of(c.job().target);
                        std::error_code ec;
                        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
                            return app::JobStep{app::JobOutcome::fatal, "dat_load: brak katalogu DAT"};
                        }
                        std::vector<std::filesystem::path> files;
                        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                                 dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                            if (!entry.is_regular_file(ec)) {
                                continue;
                            }
                            std::string ext = common::utf8_of(entry.path().extension());
                            for (char& ch : ext) {
                                if (ch >= 'A' && ch <= 'Z') {
                                    ch = static_cast<char>(ch - 'A' + 'a');
                                }
                            }
                            if (ext == ".dat" || ext == ".xml") {
                                files.push_back(entry.path());
                            }
                        }
                        std::optional<emu::SystemsCatalog> catalog;
                        const auto try_load_cat = [&](const std::filesystem::path& p) {
                            if (!catalog && std::filesystem::is_regular_file(p, ec)) {
                                if (auto c2 = emu::load_systems_file(p)) {
                                    catalog = std::move(*c2);
                                }
                            }
                        };
                        try_load_cat(data_dir / "systems.json");
                        try_load_cat(data_dir / "data" / "systems.json");
                        const auto total = static_cast<std::int64_t>(files.size());
                        std::ignore = c.set_progress(0, total, "dat");
                        std::int64_t done = 0;
                        for (const auto& f : files) {
                            std::string xml;
                            {
                                std::ifstream in(f, std::ios::binary);
                                if (in) {
                                    xml.assign(std::istreambuf_iterator<char>(in),
                                               std::istreambuf_iterator<char>());
                                }
                            }
                            if (!xml.empty()) {
                                const std::string stem = common::utf8_of(f.stem());
                                std::string low = stem;
                                for (char& ch : low) {
                                    if (ch >= 'A' && ch <= 'Z') {
                                        ch = static_cast<char>(ch - 'A' + 'a');
                                    }
                                }
                                const api::DatKind kind =
                                    low.find("redump") != std::string::npos ? api::DatKind::redump
                                    : low.find("mame") != std::string::npos ? api::DatKind::mame
                                                                            : api::DatKind::no_intro;
                                std::string sys = stem;
                                if (const std::size_t lp = sys.find(" ("); lp != std::string::npos) {
                                    sys.resize(lp);
                                }
                                if (catalog) {
                                    if (const auto* def = catalog->find(sys)) {
                                        sys = def->id;
                                    } else if (const auto* def2 = catalog->find(stem)) {
                                        sys = def2->id;
                                    }
                                }
                                std::ignore = emu::load_dat_to_db(db, kind, sys, "local", xml, now());
                            }
                            ++done;
                            std::ignore = c.set_progress(done, total, "dat");
                        }
                        return app::JobStep{app::JobOutcome::done, {}};
                    }});
        executor.on(
            api::ServerJobKind::rom_index, InBackground{[this](app::JobContext& c) -> app::JobStep {
                auto st = db.prepare("SELECT id, path FROM library_roots WHERE kind = 'roms'");
                if (!st) {
                    return app::JobStep{app::JobOutcome::fatal, "rom_index: prepare failed"};
                }
                const std::string& target = c.job().target;
                std::vector<std::pair<std::int64_t, std::string>> targets;
                while (true) {
                    const auto row = st->step();
                    if (!row || !*row) {
                        break;
                    }
                    const std::int64_t rid = st->column_int(0);
                    if (target.empty() || target == std::to_string(rid)) {
                        targets.emplace_back(rid, st->column_text(1));
                    }
                }
                for (const auto& [rid, rpath] : targets) {
                    const auto res = emu::index_rom_root(
                        db, rid, common::path_of(rpath), now(),
                        [&c](std::uint64_t seen, std::uint64_t hashed) {
                            std::ignore = c.set_progress(static_cast<std::int64_t>(hashed),
                                                         static_cast<std::int64_t>(seen), "scan");
                        },
                        [](const std::function<void()>& fn) { app::DbLock::unlocked(fn); });
                    if (!res) {
                        return app::JobStep{app::JobOutcome::fatal, res.error()};
                    }
                    // Publikacja zindeksowanych ROM-ów do `systems`, `games` (`source='emu'`) i
                    // `rom_variants`, żeby od razu pojawiały się w `es-client.exe`.
                    if (auto tx = db.begin()) {
                        auto sel = db.prepare(
                            "SELECT p.rel_path, COALESCE(fo.size, 0) "
                            "FROM root_file_paths p "
                            "JOIN file_objects fo ON fo.id = p.object_id "
                            "WHERE p.root_id = ?1");
                        auto ins_sys = db.prepare(
                            "INSERT OR IGNORE INTO systems(id, name, family, kind) "
                            "VALUES(?1, ?2, 'other', 'mixed')");
                        auto find_game = db.prepare(
                            "SELECT id FROM games WHERE source = 'emu' AND system_id = ?1 AND title = ?2 "
                            "AND deleted = 0 LIMIT 1");
                        auto next_rev = db.prepare("SELECT COALESCE(MAX(rev), 0) + 1 FROM games");
                        auto ins_game = db.prepare(
                            "INSERT INTO games(source, system_id, title, sort_title, flags, rev, updated_at, "
                            "deleted) VALUES('emu', ?1, ?2, ?3, 0, ?4, ?5, 0)");
                        auto ins_var = db.prepare(
                            "INSERT INTO rom_variants(game_id, system_id, name, base_title, size, verified) "
                            "SELECT ?1, ?2, ?3, ?4, ?5, 1 "
                            "WHERE NOT EXISTS(SELECT 1 FROM rom_variants WHERE game_id = ?1 AND name = ?3)");
                        if (sel && ins_sys && find_game && next_rev && ins_game && ins_var &&
                            sel->bind_int(1, rid)) {
                            std::int64_t rev = 1;
                            if (auto r = next_rev->step(); r && *r) {
                                rev = next_rev->column_int(0);
                            }
                            const std::int64_t ts = now();
                            while (true) {
                                auto row = sel->step();
                                if (!row || !*row) {
                                    break;
                                }
                                std::string rel = sel->column_text(0);
                                const std::int64_t fsize = sel->column_int(1);
                                for (char& ch : rel) {
                                    if (ch == '\\') {
                                        ch = '/';
                                    }
                                }
                                const std::size_t ls = rel.rfind('/');
                                const std::string parent =
                                    ls == std::string::npos ? std::string() : rel.substr(0, ls);
                                const std::string fname = ls == std::string::npos ? rel : rel.substr(ls + 1);
                                const std::size_t ps = parent.rfind('/');
                                const std::string sys_name =
                                    parent.empty()
                                        ? std::string("ROM")
                                        : (ps == std::string::npos ? parent : parent.substr(ps + 1));
                                std::string sys_id;
                                for (char ch : sys_name) {
                                    if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
                                        sys_id.push_back(ch);
                                    } else if (ch >= 'A' && ch <= 'Z') {
                                        sys_id.push_back(static_cast<char>(ch - 'A' + 'a'));
                                    } else if (!sys_id.empty() && sys_id.back() != '_') {
                                        sys_id.push_back('_');
                                    }
                                }
                                if (sys_id.empty()) {
                                    sys_id = "rom";
                                }
                                if (sys_id.size() > 32) {
                                    sys_id.resize(32);
                                }
                                std::string title = fname;
                                if (const std::size_t dot = title.rfind('.');
                                    dot != std::string::npos && dot > 0) {
                                    title.resize(dot);
                                }
                                if (const std::size_t lp = title.find(" (");
                                    lp != std::string::npos && lp > 0) {
                                    title.resize(lp);
                                }
                                if (title.empty()) {
                                    title = fname;
                                }
                                std::string sort_t = title;
                                for (char& ch : sort_t) {
                                    if (ch >= 'A' && ch <= 'Z') {
                                        ch = static_cast<char>(ch - 'A' + 'a');
                                    }
                                }
                                if (ins_sys->reset() && ins_sys->bind_text(1, sys_id) &&
                                    ins_sys->bind_text(2, sys_name)) {
                                    std::ignore = ins_sys->step();
                                }
                                std::int64_t gid = 0;
                                if (find_game->reset() && find_game->bind_text(1, sys_id) &&
                                    find_game->bind_text(2, title)) {
                                    if (auto gr = find_game->step(); gr && *gr) {
                                        gid = find_game->column_int(0);
                                    }
                                }
                                if (gid == 0) {
                                    if (ins_game->reset() && ins_game->bind_text(1, sys_id) &&
                                        ins_game->bind_text(2, title) && ins_game->bind_text(3, sort_t) &&
                                        ins_game->bind_int(4, rev++) && ins_game->bind_int(5, ts)) {
                                        if (ins_game->step()) {
                                            gid = db.last_insert_rowid();
                                        }
                                    }
                                }
                                if (gid > 0 && ins_var->reset() && ins_var->bind_int(1, gid) &&
                                    ins_var->bind_text(2, sys_id) && ins_var->bind_text(3, fname) &&
                                    ins_var->bind_text(4, title) && ins_var->bind_int(5, fsize)) {
                                    std::ignore = ins_var->step();
                                }
                            }
                            std::ignore = tx->commit();
                        }
                    }
                }
                return app::JobStep{app::JobOutcome::done};
            }});
    }

    // Pętla zadań w tle (ARCHITECTURE §5): jedna paczka pod `db_mutex`, muteks zwalniany między paczkami.
    void run_jobs(const std::stop_token& stop) {
        while (!stop.stop_requested()) {
            bool worked = false;
            bool failed = false;
            try {
                const app::DbLock lock(hub->db_mutex());
                const std::int64_t t = now();
                if (auto s = scheduler.tick(t); !s) {
                    std::cerr << "es-server: harmonogram: " << s.error().message << '\n';
                }
                if (auto s = gog_sync->tick(t); !s) {
                    std::cerr << "es-server: harmonogram GOG: " << s.error().message << '\n';
                }
                auto job = executor.run_one(t);
                if (!job) {
                    std::cerr << "es-server: zadanie: " << job.error().message << '\n';
                } else if (*job) {
                    worked = true;
                    ++job_steps;
                }
            } catch (const std::exception& e) {
                failed = true;
                std::cerr << "es-server: wyjatek w petli zadan: " << e.what() << '\n';
            } catch (...) {
                failed = true;
                std::cerr << "es-server: nieznany wyjatek w petli zadan\n";
            }
            if (!worked) {
                std::unique_lock lock(wake_mu);
                const auto wait_for = failed ? std::chrono::milliseconds{1'000} : job_tick;
                (void)wake.wait_for(lock, stop, wait_for, [] { return false; });
            }
        }
    }
};

Server::Server(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Server::~Server() {
    stop();
}

std::expected<std::unique_ptr<Server>, std::string> Server::start(const ServerConfig& cfg,
                                                                  const ServerOptions& options) {
    std::error_code ec;
    std::filesystem::create_directories(cfg.data_dir / "tls", ec);
    if (ec) {
        return std::unexpected("nie można utworzyć " + common::utf8_of(cfg.data_dir) + ": " +
                               es::common::error_text(ec));
    }
    auto db = infra::Database::open(cfg.data_dir / "server.sqlite");
    if (!db) {
        return std::unexpected("baza: " + db.error().message);
    }
    if (auto m = infra::migrate(*db, infra::server_migrations()); !m) {
        return std::unexpected("migracje: " + m.error().message);
    }
    auto id = load_or_create_server_id(*db);
    if (!id) {
        return std::unexpected(id.error());
    }
    auto secrets = infra::SecretStore::open(cfg.data_dir / "secrets.bin");
    if (!secrets) {
        return std::unexpected("sejf secrets.bin: " + secrets.error().message);
    }
    infra::CertStore certs(cfg.data_dir / "tls", *secrets);
    auto tls = certs.load_or_create(subject_of(cfg));
    if (!tls) {
        return std::unexpected("certyfikat TLS: " + tls.error().message);
    }
    if (auto recovered = infra::JobStore(*db).recover_running(options.now ? options.now() : system_now());
        !recovered) {
        return std::unexpected("zadania: " + recovered.error().message);
    }

    auto impl = std::make_unique<Impl>(cfg, options, std::move(*db), std::move(*secrets), std::move(*tls),
                                       std::move(*id));
    if (!impl->adopt->lock_store()) {  // ADR 0016: serwer jedynym piszącym w przejętym magazynie GOG
        return std::unexpected("magazyn GOG: nie można otworzyć es-server.lock (inny proces go używa?)");
    }
    http::TlsServerOptions o;
    for (const ListenAddress& a : cfg.private_listeners) {
        o.listeners.push_back(listener_of(a, api::NetworkZone::private_));
    }
    if (cfg.public_listener) {
        o.listeners.push_back(listener_of(*cfg.public_listener, api::NetworkZone::public_));
    }
    o.cert_pem = impl->tls.cert_pem;
    o.key_pem = std::string(impl->tls.key_pem.reveal());
    Impl* raw = impl.get();
    o.maintenance = [raw] {
        if (auto r = raw->auth->purge_expired(); !r) {
            std::cerr << "es-server: sprzątanie tokenów nie powiodło się\n";
        }
    };
    auto server = http::TlsServer::start(std::move(o), *impl->dispatcher, *impl->hub);
    if (!server) {
        return std::unexpected("nasłuch: " + server.error());
    }
    impl->server = std::move(*server);

    if (options.admin_pipe) {
        const std::uint16_t port = impl->server->bound().front().port();
        impl->admin = std::make_unique<app::AdminService>(
            impl->accounts, *impl->auth, impl->secrets, impl->jobs,
            app::AdminConfig{
                impl->server_id,
                impl->tls.spki_sha256,
                cfg.hosts.front(),
                port,
                {api::ServerJobKind::gc, api::ServerJobKind::gog_verify, api::ServerJobKind::rom_index,
                 api::ServerJobKind::dat_load},  // obsługa w `executor`
                cfg.data_dir},
            [raw] { return raw->now(); });
        impl->admin_dispatcher =
            std::make_unique<http::AdminDispatcher>(*impl->admin, impl->gog_auth.get(), impl->gog_sync.get(),
                                                    impl->adopt.get(), impl->gog_verify.get(), &impl->media);
        admin_ipc::ServerOptions po;
        po.pipe_name = *options.admin_pipe;
        po.console_session = options.admin_console_session;
        po.events = [raw](admin_ipc::EventsChannel& channel) {
            serve_panel(*raw->hub, channel, [raw] { return raw->now(); });
        };
        auto pipe = admin_ipc::PipeServer::start(
            std::move(po), [raw](const admin_ipc::Request& req, const admin_ipc::LocalCaller& caller) {
                const app::DbLock lock(raw->hub->db_mutex());
                return raw->admin_dispatcher->handle(req, "local:" + caller.sid);
            });
        if (!pipe) {
            impl->server->stop();
            return std::unexpected("panel lokalny (named pipe): " + pipe.error().message);
        }
        impl->pipe = std::move(*pipe);
    }
    impl->job_thread = std::jthread([raw](const std::stop_token& st) { raw->run_jobs(st); });
    return std::unique_ptr<Server>(new Server(std::move(impl)));
}

void Server::stop() noexcept {
    if (!impl_) {
        return;
    }
    if (impl_->job_thread.joinable()) {
        impl_->job_thread.request_stop();
        impl_->job_thread.join();
    }
    if (impl_->gog_ingest) {
        impl_->gog_ingest->join_pending();
    }
    if (impl_->pipe) {
        impl_->pipe->stop();
    }
    if (impl_->server) {
        impl_->server->stop();
    }
}

std::vector<boost::asio::ip::tcp::endpoint> Server::bound() const {
    return impl_->server->bound();
}

const std::string& Server::server_id() const noexcept {
    return impl_->server_id;
}

const std::string& Server::spki_sha256() const noexcept {
    return impl_->tls.spki_sha256;
}

std::uint64_t Server::job_steps() const noexcept {
    return impl_->job_steps.load();
}

}  // namespace es::srv::main
