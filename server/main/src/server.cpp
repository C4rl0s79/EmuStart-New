#include "es/srv/main/server.hpp"

#include "es/api/job_text.hpp"
#include "es/common/diag.hpp"
#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/common/version.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"
#include "es/imgdec/image_decoder.hpp"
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
#include "es/srv/emu/arcade_categories.hpp"
#include "es/srv/emu/arcade_index.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/client_release_check.hpp"
#include "es/srv/emu/core_catalog.hpp"
#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/emu_package.hpp"
#include "es/srv/emu/emulator_admin.hpp"
#include "es/srv/emu/igdb_sync.hpp"
#include "es/srv/emu/launchbox.hpp"
#include "es/srv/emu/release_groups.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/emu/rom_indexer.hpp"
#include "es/srv/emu/rom_package.hpp"
#include "es/srv/emu/rom_rules.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/gog/gog_library.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/http/admin.hpp"
#include "es/srv/http/events.hpp"
#include "es/srv/http/http.hpp"
#include "es/srv/http/tls_server.hpp"
#include "es/srv/http/web_portal.hpp"
#include "es/srv/infra/account_store.hpp"
#include "es/srv/infra/cert_store.hpp"
#include "es/srv/infra/client_release.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/db_recovery.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/save_store.hpp"
#include "es/srv/infra/secret_store.hpp"
#include "es/srv/infra/series_art.hpp"
#include "es/srv/main/start_progress.hpp"
#include "es/storage/atomic_file.hpp"

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ws2tcpip.h>
#endif

namespace es::srv::main {

namespace {

// Katalog `es-server.exe` (obok leżą `es-imgdec.exe` i `data\*.json`).
std::filesystem::path exe_dir() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return std::filesystem::path(buf).parent_path();
}

// `es-imgdec.exe` obok `es-server.exe` (kopiowany przy budowaniu); brak → grafiki GOG nie są pobierane.
std::filesystem::path imgdec_exe() {
    return exe_dir() / "es-imgdec.exe";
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

// Zadanie z siecią: przerwane zamykaniem serwera wraca do kolejki bez błędu i bez opóźnienia.
struct Interruptible {
    InBackground job;
    const std::atomic<bool>* stopping;

    app::JobStep operator()(app::JobContext& ctx) const {
        app::JobStep step = job(ctx);
        const bool failed = step.outcome == app::JobOutcome::retry || step.outcome == app::JobOutcome::fatal;
        return failed && *stopping ? app::JobStep{app::JobOutcome::more, {}} : std::move(step);
    }
};

// Zadanie z terminem dobowym, potrzebne od razu: harmonogram trzyma już w kolejce jutrzejsze i samo `enqueue`
// oddałoby je bez zmiany terminu.
bool queue_now(infra::JobStore& jobs, api::ServerJobKind kind, std::int64_t at,
               std::string_view target = {}) {
    const std::array<std::string, 1> all{std::string(target)};
    return jobs.enqueue_batch(kind, all, 0, at, at).has_value();
}

std::string item_name(const emu::NeededItem& item) {
    return item.emulator_id.empty() ? "core:" + item.core : item.emulator_id;
}

using DoneItems = std::set<std::string, std::less<>>;

// Pierwsza pozycja, której zadanie jeszcze nie zrobiło.
auto next_item(const std::vector<emu::NeededItem>& items, const DoneItems& done) {
    return std::ranges::find_if(items, [&](const auto& i) { return !done.contains(item_name(i)); });
}

std::int64_t items_done(const std::vector<emu::NeededItem>& items, const DoneItems& done) {
    return std::ranges::count_if(items, [&](const auto& i) { return done.contains(item_name(i)); });
}

constexpr std::string_view kRomRulesKey = "roms.rules_rev";
constexpr std::string_view kArcadeCatKey = "arcade.categories.sig";
constexpr std::string_view kEmuCheckedKey = "emu.checked_by";  // wersja serwera, która sprawdziła emulatory

emu::ArcadeCategories load_arcade_categories_for(const std::filesystem::path& catalog_dir) {
    auto cats = emu::load_arcade_categories(catalog_dir);
    if (cats.signature.empty()) {
        cats = emu::load_arcade_categories(exe_dir() / "catalog");
    }
    return cats;
}
// Chunki GOG są zapisywane bez czekania na nośnik; system oddaje je w sekundy, reszta to zapas.
constexpr std::int64_t kUnsafeWindowMs = 10LL * 60 * 1000;
constexpr std::int64_t kGcIntervalMs = 24LL * 60 * 60 * 1000;
constexpr std::ptrdiff_t kConcurrentHashes = 2;
constexpr int kRomRequestPriority = 100;  // klient czeka na grę
constexpr milliseconds kRomStep{2'000};   // paczka liczenia sum: zamknięcie serwera czeka najwyżej tyle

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

// Dopuszczalne `Host`: nazwy serwera i strona za tunelem.
std::vector<std::string> hosts_of(const ServerConfig& cfg) {
    std::vector<std::string> hosts = cfg.hosts;
    if (cfg.public_listener && !cfg.tunnel_host.empty()) {
        hosts.push_back(cfg.tunnel_host);
    }
    return hosts;
}

// Adresy IPv4 tego komputera (LAN, VPN) do wyboru w panelu; bez adresów 169.254 (karta bez sieci).
std::vector<std::string> local_addresses() {
    std::vector<std::string> out{"127.0.0.1"};
    boost::system::error_code ec;
    const std::string name = boost::asio::ip::host_name(ec);
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (ec || getaddrinfo(name.c_str(), nullptr, &hints, &list) != 0) {
        return out;
    }
    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(list, freeaddrinfo);
    for (const addrinfo* i = list; i != nullptr && out.size() < 32; i = i->ai_next) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(i->ai_addr);
        std::string a = boost::asio::ip::address_v4(ntohl(v4->sin_addr.s_addr)).to_string();
        if (!a.starts_with("169.254.") && std::ranges::find(out, a) == out.end()) {
            out.push_back(std::move(a));
        }
    }
    return out;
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
    infra::RunMarker marker;  // pierwszy: znika dopiero po zamknięciu bazy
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
    std::unique_ptr<emu::RomPackager> rom_packager;
    ServerConfig active;  // konfiguracja działających nasłuchów
    std::unique_ptr<http::WebPortal> portal;
    std::unique_ptr<http::Dispatcher> dispatcher;
    std::unique_ptr<http::EventHub> hub;
    // GOG (ADR 0001): klient HTTPS z allowlistą hostów GOG i logowanie serwera.
    std::unique_ptr<net::PublicHttpsClient>
        gog_login;  // tokeny: `stop` go nie przerywa (nowy token by zginął)
    std::unique_ptr<net::PublicHttpsClient> gog_http;
    std::unique_ptr<gog::GogAuth> gog_auth;
    std::unique_ptr<gog::GogApi> gog_api;
    std::unique_ptr<gog::GogSync> gog_sync;
    std::unique_ptr<net::PublicHttpsClient> gog_cdn;  // CDN GOG: bez limitu tempa na host, bez tokenu
    std::unique_ptr<gog::GogIngest> gog_ingest;
    std::unique_ptr<net::PublicHttpsClient> gog_images;  // grafiki GOG (5b-6): tylko images.gog-statics.com
    std::unique_ptr<imgdec::ImageDecoder> imgdec;
    std::unique_ptr<gog::GogLibrary> gog_library;         // gra GOG w bibliotece i opisy (5a-9)
    std::unique_ptr<gog::GogVerify> gog_verify;           // weryfikacja magazynu GOG w tle (5b-4a)
    emu::SystemsCatalog systems;                          // `data\systems.json` (6b-4)
    emu::EmulatorCatalog emu_catalog;                     // `data\emulators.json`, `cores.json` (6b-8b)
    std::unique_ptr<net::PublicHttpsClient> emu_http;     // wydawcy emulatorów (allowlista ADR 0004)
    std::unique_ptr<net::PublicHttpsClient> igdb_http;    // IGDB, logowanie Twitcha i Wikidata (ADR 0020)
    std::unique_ptr<net::PublicHttpsClient> igdb_images;  // pliki okładek, bez klucza (8-60)
    storage::SecretValue igdb_key;                        // klucz, z którym działa `igdb_query`
    catalog::IgdbQuery igdb_query;                        // trzyma token między paczkami
    std::filesystem::path emu_downloads;                  // paczki wydań emulatorów (6b-8b)
    std::unique_ptr<infra::SeriesArt> series_art;         // ilustracje serii (8-6); używa ich `dispatcher`
    std::unique_ptr<infra::SaveStore> saves;              // zapisy gier (6c); używa ich `dispatcher`
    std::filesystem::path clients_dir;                    // wydanie klienta dla klientów i strony (8-2)
    std::filesystem::path releases_dir;                   // nowsza wersja serwera do zainstalowania (8-3)
    std::atomic<bool> updating{false};
    std::unique_ptr<http::TlsServer> server;
    // Panel lokalny (ADR 0019): powstaje po nasłuchu TLS, bo `enroll_uri` potrzebuje rzeczywistego portu.
    std::unique_ptr<infra::DbBackup> backup;  // kopie zapasowe (6b-17); używa go `admin`
    std::unique_ptr<app::AdminService> admin;
    std::unique_ptr<emu::EmulatorAdmin> emulator_admin;
    std::unique_ptr<http::AdminDispatcher> admin_dispatcher;
    std::unique_ptr<admin_ipc::PipeServer> pipe;

    std::atomic<bool> unsaved{false};  // zmiana z klienta albo panelu czeka na zapis na nośnik
    milliseconds job_tick;
    std::filesystem::path catalog_dir;
    std::atomic<std::uint64_t> job_steps{0};
    std::mutex wake_mu;
    std::condition_variable_any wake;
    std::atomic<bool> stopping{false};
    std::jthread job_thread;
    std::jthread checkpoint_thread;

    // Link dla urządzenia: nazwa z certyfikatu, adresy prywatnych nasłuchów (LAN, Tailscale), na końcu tunel.
    // Pod blokadą bazy (jak podmiana `server`).
    std::string enroll_uri(std::string_view code) {
        const auto port_of = [this](std::size_t i) {  // port 0 w testach: prawdziwy zna dopiero nasłuch
            return std::to_string(server ? server->bound().at(i).port()
                                         : active.private_listeners.at(i).port);
        };
        std::string uri = "esn-enroll:?host=" + active.hosts.front() + "&port=" + port_of(0);
        for (std::size_t i = 0; i < std::min<std::size_t>(active.private_listeners.size(), 8); ++i) {
            const auto addr = boost::asio::ip::make_address(active.private_listeners.at(i).address);
            const std::string text = addr.to_string();
            if (!addr.is_loopback() && text != active.hosts.front()) {
                uri += "&alt=" + (addr.is_v6() ? "[" + text + "]" : text) + ":" + port_of(i);
            }
        }
        if (active.public_listener && !active.tunnel_host.empty()) {
            uri += "&web=" + active.tunnel_host;
        }
        return uri + "&code=" + std::string(code) + "&fp=" + tls.spki_sha256;
    }

    bool group_releases() {
        auto tx = db.begin();
        return tx && emu::group_releases(db, library_store, systems) && tx->commit();
    }

    // Nasłuchy z konfiguracji: start serwera i przeładowanie z panelu (żaden `TlsServer` wtedy nie działa).
    std::size_t public_per_second = ServerOptions{}.public_requests_per_second;
    http::TlsServerOptions listen_options(const ServerConfig& cfg) {
        active = cfg;
        dispatcher->set_hosts(hosts_of(cfg));
        dispatcher->set_name(cfg.name);
        auth->set_allow_public_enroll(cfg.allow_public_enroll);
        const std::string web_host = cfg.public_listener ? cfg.tunnel_host : std::string{};
        portal->configure(
            {web_host, [this](std::string_view code) { return enroll_uri(code); }, clients_dir});
        dispatcher->set_clients_dir(clients_dir);
        dispatcher->set_series_art(series_art.get());
        dispatcher->set_description_refresh([this] {
            return queue_now(jobs, api::ServerJobKind::launchbox_sync, now()) &&
                   queue_now(jobs, api::ServerJobKind::description_resolve, now(), emu::kIgdbTarget);
        });
        dispatcher->set_release_fixer(
            [this](std::string_view game, const api::ReleaseFix& fix, std::string_view actor) {
                return emu::set_release_fix(db, library_store, systems, game, fix, actor, now());
            });
        dispatcher->set_saves(saves.get());
        http::TlsServerOptions o;
        o.threads = 8;  // logowanie Google zajmuje wątek na czas zapytania (najwyżej 2 naraz, `WebPortal`)
        for (const ListenAddress& a : cfg.private_listeners) {
            o.listeners.push_back(listener_of(a, api::NetworkZone::private_));
        }
        if (cfg.public_listener) {
            o.listeners.push_back(listener_of(*cfg.public_listener, api::NetworkZone::public_));
            o.tunnel_host = cfg.tunnel_host;
        }
        o.public_limits.max_requests_per_second = public_per_second;
        o.cert_pem = tls.cert_pem;
        o.key_pem = std::string(tls.key_pem.reveal());
        o.maintenance = [this] {
            if (auto r = auth->purge_expired(); !r) {
                std::cerr << "es-server: sprzątanie tokenów nie powiodło się\n";
            }
        };
        o.changed = [this] { unsaved = true; };
        return o;
    }

    bool relistening = false;  // pod blokadą bazy

    // Przełączenie nasłuchów w działającym serwerze (panel). Gdy nowe nie wstają, wracają poprzednie.
    std::expected<void, std::string> relisten(const ServerConfig& next) {
        if (relistening) {
            return std::unexpected("trwa już zmiana adresu serwera");
        }
        const ServerConfig previous = active;
        if (server) {
            // `stop` czeka na wątki, a te mogą czekać na blokadę bazy trzymaną przez to żądanie.
            // W tym czasie drugie żądanie panelu nie może ruszyć tego samego nasłuchu.
            relistening = true;
            app::DbLock::unlocked([this] { server->stop(); });
            relistening = false;
            server.reset();
        }
        auto started = http::TlsServer::start(listen_options(next), *dispatcher, *hub);
        if (started) {
            server = std::move(*started);
            return {};
        }
        std::string why = "nasłuch: " + started.error();
        std::cerr << "es-server: zmiana nasłuchu nie powiodła się: " << why << '\n';
        auto back = http::TlsServer::start(listen_options(previous), *dispatcher, *hub);
        if (!back) {
            std::cerr << "es-server: brak nasłuchu, poprzedni adres też nie działa: " << back.error() << '\n';
            return std::unexpected(why + "; poprzedni adres też nie działa: " + back.error());
        }
        server = std::move(*back);
        return std::unexpected(why + ". Serwer dalej działa pod poprzednim adresem.");
    }

    api::ServerUpdate update_info(const std::optional<std::string>& failed) {
        api::ServerUpdate out;
        out.version = std::string(common::kVersion);
        out.failed = failed;
        if (auto next = emu::waiting_server_release(releases_dir, common::kVersion)) {
            out.available = std::move(next->version);
        }
        return out;
    }

    std::expected<void, std::string> install_update(const ServerOptions& options) {
        if (updating.exchange(true)) {
            return std::unexpected("aktualizacja serwera już trwa");
        }
        const auto version = app::DbLock::unlocked([&] {
            return emu::unpack_server_release(releases_dir, options.update_files,
                                              exe_dir() / "es-extract.exe", common::kVersion);
        });
        if (!version) {
            updating = false;
            return std::unexpected(version.error());
        }
        options.on_update_requested(*version);
        return {};
    }

    api::ServerListen listen_info() {
        api::ServerListen out;
        // Pytanie systemu o adresy może potrwać: bez blokady bazy, zanim odczytamy konfigurację.
        app::DbLock::unlocked([&out] { out.addresses = local_addresses(); });
        const ListenAddress& first = active.private_listeners.front();
        out.address = first.address;
        out.port = server ? server->bound().front().port() : first.port;
        out.local_only = !active.public_listener &&
                         std::ranges::all_of(active.private_listeners, [](const ListenAddress& l) {
                             return boost::asio::ip::make_address(l.address).is_loopback();
                         });
        if (std::ranges::find(out.addresses, out.address) == out.addresses.end()) {
            out.addresses.push_back(out.address);
        }
        return out;
    }

    // Najpierw nasłuch, potem plik: przerwanie w trakcie zostawia działającą, starą konfigurację na dysku.
    std::expected<void, std::string> set_listen(const std::filesystem::path& file,
                                                const api::ServerListenChange& change) {
        const auto text = read_config_text(file);
        if (!text) {
            return std::unexpected(text.error());
        }
        const auto next =
            with_private_address(*text, {change.address, static_cast<std::uint16_t>(change.port)});
        if (!next) {
            return std::unexpected(next.error());
        }
        const ServerConfig previous = active;
        if (auto r = relisten(parse_config(*next).value()); !r) {
            return r;
        }
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(next->data());
        if (storage::write_file_atomic(file, {bytes, next->size()}) != storage::AtomicWrite::ok) {
            if (relisten(previous)) {
                return std::unexpected("nie można zapisać pliku konfiguracji; wrócił poprzedni adres");
            }
            return std::unexpected(
                "nie można zapisać pliku konfiguracji i nie udało się wrócić do poprzedniego "
                "adresu. Uruchom serwer ponownie, wróci adres z pliku.");
        }
        return {};
    }

    Impl(infra::RunMarker run_marker, const ServerConfig& cfg, const ServerOptions& opt,
         infra::Database database, infra::SecretStore sec, infra::TlsMaterial material, std::string id)
        : marker(std::move(run_marker)),
          now(opt.now ? opt.now : std::function<std::int64_t()>(system_now)),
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
                                                    {api::ServerJobKind::gog_verify, "", kGcIntervalMs, 0},
                                                    {api::ServerJobKind::emu_check, "", kGcIntervalMs, 0},
                                                    {api::ServerJobKind::client_release_check, "",
                                                     kGcIntervalMs, 0},
                                                    // shortcut: jeden termin dla wszystkich folderów, osobny
                                                    // gdy panel pozwoli ustawić `scan_interval_h`
                                                    {api::ServerJobKind::rom_index, "", kGcIntervalMs, 0},
                                                    {api::ServerJobKind::launchbox_sync, "", kGcIntervalMs,
                                                     0},
                                                    {api::ServerJobKind::description_resolve,
                                                     std::string(emu::kIgdbTarget), kGcIntervalMs, 0}}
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
        net::PublicHttpsOptions google_opt;
        google_opt.allowed_hosts = {"oauth2.googleapis.com"};
        google_opt.timeout = std::chrono::seconds(10);
        google_opt.max_response_bytes = std::size_t{64} << 10U;
        google_opt.max_redirects = 0;
        // Fałszywy alarm analizatora przy przeniesieniu `google_opt`.
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
        portal = std::make_unique<http::WebPortal>(
            *auth, accounts, secrets,
            [client = std::make_shared<net::PublicHttpsClient>(std::move(google_opt))](
                const net::PublicRequest& r) { return client->send(r); },
            [this] { return now(); });
        dispatcher->set_portal(portal.get());
        dispatcher->set_media_limit(opt.media_per_minute);
        public_per_second = opt.public_requests_per_second;
        rom_packager = std::make_unique<emu::RomPackager>(db, content);
        dispatcher->set_rom_packages(
            [this](std::int64_t variant) -> std::expected<emu::RomState, std::string> {
                auto state = rom_packager->state(variant, now());
                if (state && state->readiness == emu::RomReadiness::preparing &&
                    !enqueue_rom(variant, kRomRequestPriority)) {
                    return std::unexpected("zlecenie przygotowania gry: baza");
                }
                return state;
            });
        hub = std::make_unique<http::EventHub>(*auth, library_store, http::EventHubOptions{},
                                               [this] { return now(); });
        hub->set_jobs(&jobs);  // postęp zadań dla panelu lokalnego
        net::PublicHttpsOptions gog_opt;
        gog_opt.allowed_hosts = {"auth.gog.com"};
        gog_login = std::make_unique<net::PublicHttpsClient>(gog_opt);
        gog_opt.allowed_hosts = {"embed.gog.com", "api.gog.com", "content-system.gog.com"};
        // 5d-1: bez sztucznego odstępu (GogGui: 8 równoległych zapytań); 429 od GOG = ponowienie zadania.
        gog_http = std::make_unique<net::PublicHttpsClient>(std::move(gog_opt));
        gog_auth = std::make_unique<gog::GogAuth>(
            db, secrets, [this](const net::PublicRequest& r) { return gog_login->send(r); },
            [this] { return now(); });
        hub->set_gog([this] { return gog_auth->auth_required(); });
        gog_api = std::make_unique<gog::GogApi>(
            *gog_auth, [this](const net::PublicRequest& r) { return gog_http->send(r); });
        gog_sync = std::make_unique<gog::GogSync>(db, *gog_auth, *gog_api, jobs, [this] { return now(); });
        executor.on(
            api::ServerJobKind::gog_library_refresh,
            Interruptible{{[this](app::JobContext& c) { return gog_sync->library_refresh(c); }}, &stopping});
        executor.on(api::ServerJobKind::gog_check,
                    Interruptible{{[this](app::JobContext& c) { return gog_sync->check(c); }}, &stopping});
        gog_sync->set_stopping([this] { return stopping.load(); });
        // Magazyn GOG (ADR 0016) `<server_data>/store/gog`; do przejęcia archiwum GogGui (5b) go nie ma, więc
        // nic nie jest pobierane (decyzja użytkownika 2026-12-08).
        content.set_gog_root(cfg.data_dir / "store" / "gog");
        emu_downloads = cfg.data_dir / "emu" / "downloads";
        clients_dir = cfg.data_dir / "clients";
        saves = std::make_unique<infra::SaveStore>(db, cfg.data_dir / "saves");
        series_art = std::make_unique<infra::SeriesArt>(cfg.data_dir / "series-art");
        releases_dir = cfg.data_dir / "server-release";
        catalog_dir = cfg.data_dir / "catalog";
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
            imgdec = std::make_unique<imgdec::ImageDecoder>(exe);
            net::PublicHttpsOptions img_opt;
            img_opt.allowed_hosts = {"images.gog-statics.com"};
            img_opt.max_response_bytes = std::size_t{16} << 20U;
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
                            bytes, imgdec::DecodeRequest{2000,
                                                         {api::MediaVariant::w256, api::MediaVariant::w512,
                                                          api::MediaVariant::w1024}});
                    });
                }});
        } else {
            std::cerr << "es-server: brak es-imgdec.exe obok es-server.exe — grafiki GOG nie są pobierane\n";
        }
        gog_sync->set_library(gog_library.get());
        // Manifesty planu bez blokady bazy: synchronizacja sprawdza wiele gier naraz (5d-1).
        gog_sync->set_cdn_transport([this](const net::PublicRequest& r) {
            return app::DbLock::unlocked([&] { return gog_cdn->send(r); });
        });
        gog_sync->set_gog_root([this] { return content.gog_root(); });
        gog_ingest->set_library(gog_library.get());
        gog_ingest->set_stopping([this] { return stopping.load(); });
        executor.on(api::ServerJobKind::gog_ingest,
                    Interruptible{{[this](app::JobContext& c) { return gog_ingest->ingest(c); }}, &stopping});
        gog_verify = std::make_unique<gog::GogVerify>(db, content, jobs, [this] { return now(); });
        executor.on(api::ServerJobKind::gog_verify,
                    InBackground{[this](app::JobContext& c) { return gog_verify->step(c); }});
        // ROM-y (6b-4): katalog systemów z `data\systems.json` obok `es-server.exe`; brak = skan bez
        // systemów.
        if (auto sys = emu::load_systems_file(exe_dir() / "data" / "systems.json")) {
            systems = std::move(*sys);
            // Nowa lista tytułów działa od razu po aktualizacji serwera, bez czekania na skan (8-20).
            if (!group_releases()) {
                std::cerr << "es-server: scalanie wydań gier nie powiodło się\n";
            }
            if (auto emus = emu::load_emulators_dir(exe_dir() / "data", systems)) {
                if (auto seeded = emu::seed_catalogs(db, systems, *emus); !seeded) {
                    std::cerr << "es-server: katalogi emulacji: " << seeded.error() << '\n';
                }
                emu_catalog = std::move(*emus);
            }
        } else {
            std::cerr << "es-server: " << sys.error() << " — ROM-y bez rozpoznawania systemów\n";
        }
        executor.on(api::ServerJobKind::rom_index, [this](app::JobContext& c) {
            if (c.job().target == "checksums") {
                return InBackground{[this](app::JobContext& x) -> app::JobStep {
                    const auto r = rom_packager->checksum_step(now(), milliseconds{250});
                    if (!r) {
                        return {app::JobOutcome::retry, r.error()};
                    }
                    std::ignore = x.set_progress(static_cast<std::int64_t>(r->done),
                                                 static_cast<std::int64_t>(r->total), "checksums");
                    return {r->finished ? app::JobOutcome::done : app::JobOutcome::more};
                }}(c);
            }
            if (const auto variant = emu::rom_job_variant(c.job().target)) {
                return rom_package_step(c, *variant);  // ktoś czeka na grę: bez priorytetu tła
            }
            return InBackground{[this](app::JobContext& x) { return rom_index_step(x); }}(c);
        });
        executor.on(api::ServerJobKind::dat_load,
                    Interruptible{{[this](app::JobContext& c) { return arcade_index_step(c); }}, &stopping});
        executor.on(api::ServerJobKind::launchbox_sync,
                    Interruptible{{[this](app::JobContext& c) {
                                      const archive::ArchiveExtractor extractor(exe_dir() / "es-extract.exe");
                                      auto step = emu::launchbox_step(
                                          c, db, emu_net(c), extractor,
                                          emu_downloads.parent_path() / "launchbox", now());
                                      // Nowe pozycje w bazie LaunchBox łączą kolejne wydania (8-75).
                                      if (step.outcome == app::JobOutcome::done && !group_releases()) {
                                          return app::JobStep{app::JobOutcome::retry, "wydania gier: baza"};
                                      }
                                      return step;
                                  }},
                                  &stopping});
        net::PublicHttpsOptions emu_opt;
        for (const std::string_view h : emu::emu_allowed_hosts()) {
            emu_opt.allowed_hosts.emplace_back(h);
        }
        emu_opt.keep_alive = true;
        if (!opt.internet) {
            emu_opt.resolve = [](const std::string&) { return std::vector<boost::asio::ip::address>{}; };
        }
        emu_http = std::make_unique<net::PublicHttpsClient>(std::move(emu_opt));
        net::PublicHttpsOptions igdb_opt;
        igdb_opt.timeout = std::chrono::seconds(20);
        igdb_opt.total_timeout = std::chrono::seconds(30);
        igdb_opt.max_response_bytes = std::size_t{16} << 20U;
        igdb_opt.max_redirects = 0;  // klucz nie idzie za przekierowaniem
        if (!opt.internet) {
            igdb_opt.resolve = [](const std::string&) { return std::vector<boost::asio::ip::address>{}; };
        }
        igdb_opt.allowed_hosts = {std::string(catalog::kIgdbImageHost)};
        // Do 80 plików w paczce (okładki i tła), a zadania serwera idą po kolei.
        net::PublicHttpsOptions image_opt = igdb_opt;
        image_opt.timeout = std::chrono::seconds(5);
        image_opt.total_timeout = std::chrono::seconds(10);
        image_opt.max_response_bytes = std::size_t{4} << 20U;
        igdb_images = std::make_unique<net::PublicHttpsClient>(std::move(image_opt));
        igdb_opt.allowed_hosts = {"id.twitch.tv", "api.igdb.com", std::string(catalog::kWikidataHost)};
        igdb_http = std::make_unique<net::PublicHttpsClient>(std::move(igdb_opt));
        media.set_recogniser([this](bool start) {
            if (igdb_secret().empty()) {
                return false;  // tytuły czekają na klucz
            }
            auto job = jobs.active(api::ServerJobKind::description_resolve, emu::kIgdbTarget);
            // Po błędzie i w minucie przerwy od IGDB zadanie czeka na swój termin: nowe tytuły go nie
            // przyspieszają.
            if (start && job &&
                (!*job || ((*job)->state != api::ServerJobState::retry_wait &&
                           ((*job)->next_run_at <= now() || (*job)->next_run_at > now() + 120'000)))) {
                if (!queue_now(jobs, api::ServerJobKind::description_resolve, now(), emu::kIgdbTarget)) {
                    std::cerr << "es-server: nie udalo sie zakolejkowac danych z IGDB\n";
                }
                job = jobs.active(api::ServerJobKind::description_resolve, emu::kIgdbTarget);
            }
            // Zadanie wstrzymane albo zaplanowane na jutro nie odpowie za chwilę.
            return job && *job && (*job)->state != api::ServerJobState::paused &&
                   (*job)->next_run_at <= now() + 60'000;
        });
        executor.on(api::ServerJobKind::description_resolve,
                    Interruptible{{[this](app::JobContext& c) { return igdb_job(c); }}, &stopping});
        executor.on(api::ServerJobKind::emu_check,
                    Interruptible{{[this](app::JobContext& c) { return emu_check_step(c); }}, &stopping});
        executor.on(
            api::ServerJobKind::client_release_check,
            Interruptible{{[this](app::JobContext& c) {
                              std::ignore = c.set_progress(0, 0, "check");
                              const auto own = emu::check_server_release(emu_net(c, "serwer"), releases_dir,
                                                                         common::kVersion);
                              std::ignore = c.set_progress(0, 0, "check");
                              const auto client = emu::check_client_release(emu_net(c, "klient"), clients_dir,
                                                                            common::kVersion);
                              std::string error;
                              for (const auto& [name, r] : {std::pair{"serwer", &own}, {"klient", &client}}) {
                                  std::cerr << "es-server: wydanie, " << name << ": "
                                            << (*r ? **r : "blad — " + r->error()) << '\n';
                                  if (!*r) {
                                      error +=
                                          std::string(error.empty() ? "" : "; ") + name + ": " + r->error();
                                  }
                              }
                              return error.empty() ? app::JobStep{}
                                                   : app::JobStep{app::JobOutcome::retry, std::move(error)};
                          }},
                          &stopping});
        executor.on(api::ServerJobKind::emu_ingest,
                    InBackground{[this](app::JobContext& c) { return emu_ingest_step(c); }});
    }

    // Cel `want:<rdzeń>`: rdzeń wybrany przez gracza, razem z RetroArchem (i capsimg dla Amigi).
    static constexpr std::string_view kWantedCore = "want:";
    static void keep_wanted_core(std::vector<emu::NeededItem>& items, std::string_view target) {
        const auto core = target.substr(kWantedCore.size());
        std::erase_if(items, [&](const emu::NeededItem& i) {
            return i.emulator_id != "retroarch" && i.core != core && !(core == "puae" && i.core == "capsimg");
        });
    }

    // `emu_check` (6b-8b): jedna potrzebna pozycja (emulator albo rdzeń) na krok — między pozycjami idą inne
    // zadania (pobieranie RetroArcha ~250 MB nie blokuje GOG na długo); sieć bez blokady bazy.
    app::JobStep emu_check_step(app::JobContext& c) {
        // Raz na całe sprawdzenie: świeża lista rdzeni; bez sieci zostaje poprzednia.
        if (c.job().target.empty()) {
            if (const auto cp = c.checkpoint("items"); cp && !*cp) {
                const archive::ArchiveExtractor extractor(exe_dir() / "es-extract.exe");
                const auto snapshot = emu::refresh_core_catalog(db, systems, emu_catalog, emu_net(c),
                                                                extractor, emu_downloads / "libretro-info");
                std::cerr << "es-server: lista rdzeni: "
                          << (snapshot ? *snapshot : "blad — " + snapshot.error()) << '\n';
            }
        }
        auto items = emu::needed_items(db, emu_catalog);
        if (!items) {
            return {app::JobOutcome::retry, "emu_check: " + items.error()};
        }
        // Cel = jedna pozycja: id emulatora albo `core:<nazwa>` (rdzeń: zgoda administratora, np. FBNeo).
        const std::string only = c.job().target;
        const bool requested = only.starts_with(kWantedCore);
        if (requested) {
            keep_wanted_core(*items, only);
        } else if (!only.empty()) {
            std::erase_if(*items, [&](const emu::NeededItem& i) {
                return (i.core.empty() ? i.emulator_id : "core:" + i.core) != only;
            });
        }
        auto done = c.done_items();
        if (!done) {
            return {app::JobOutcome::retry, "emu_check: baza"};
        }
        const auto next = next_item(*items, *done);
        const auto package = [&]() -> app::JobStep {
            if (!jobs.enqueue(api::ServerJobKind::emu_ingest, requested ? only : "", requested ? 1 : 0, now(),
                              now())) {
                return {app::JobOutcome::retry, "emu_check: baza"};
            }
            return {};
        };
        if (next == items->end()) {
            return done->empty() ? app::JobStep{} : package();
        }
        const emu::EmuNet net = emu_net(c);
        const emu::NeededItem& item = *next;
        const auto t0 = std::chrono::steady_clock::now();
        // Wybór rdzenia nie odświeża RetroArcha (~250 MB), jeżeli serwer już go ma.
        const auto ready = db.query_text(
            "SELECT 1 FROM package_versions WHERE package_id = 'emu:retroarch:nightly' AND state = "
            "'current'");
        auto r = requested && item.emulator_id == "retroarch" && ready && *ready
                     ? std::expected<emu::EmuCheckResult, std::string>(
                           emu::EmuCheckResult{item.emulator_id, {}, "bez zmian"})
                     : emu::check_item(db, emu_catalog, net, emu_downloads, item, now(),
                                       only.starts_with("core:"));
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
                .count();
        if (!r && stopping) {  // przerwana pozycja nie jest sprawdzona: bez przejścia do następnej
            return {app::JobOutcome::retry, "emu_check: przerwane"};
        }
        if (!r && requested &&
            item.core != emu::kCapsimg) {  // gracz czeka: ponowienie zamiast „następnym razem”
            return {app::JobOutcome::retry, "emu_check: " + r.error()};
        }
        const std::string name = item_name(item);
        if (r) {
            std::cerr << std::format("es-server: emulator {}: {} — {} ({:.1f} s)\n", name, r->version,
                                     r->outcome, static_cast<double>(ms) / 1000.0);
        } else {
            std::cerr << "es-server: emulator " << name << ": blad — " << r.error()
                      << '\n';  // następna pozycja
        }
        done->insert(name);
        if (!c.set_done_items(*done) || !c.set_progress(items_done(*items, *done), std::ssize(*items))) {
            return {app::JobOutcome::retry, "emu_check: baza"};
        }
        if (next_item(*items, *done) != items->end()) {
            return {app::JobOutcome::more, {}};
        }
        return package();
    }

    // `emu_ingest` (6b-8c): pobrane paczki → pakiety w magazynie, jedna pozycja na krok.
    app::JobStep emu_ingest_step(app::JobContext& c) {
        auto items = emu::needed_items(db, emu_catalog);
        if (!items) {
            return {app::JobOutcome::retry, "emu_ingest: " + items.error()};
        }
        const bool requested = c.job().target.starts_with(kWantedCore);
        if (requested) {
            keep_wanted_core(*items, c.job().target);
        }
        auto done = c.done_items();
        if (!done) {
            return {app::JobOutcome::retry, "emu_ingest: baza"};
        }
        const auto next = next_item(*items, *done);
        const auto total = static_cast<std::int64_t>(items->size()) + 1;  // ostatni krok: BIOS-y (6b-9b)
        if (next == items->end()) {
            const auto b = emu::package_bios(db, content, emu_catalog, now());
            std::cerr << "es-server: BIOS-y: " << (b ? *b : "blad — " + b.error()) << '\n';
            return c.set_progress(total, total) ? app::JobStep{}
                                                : app::JobStep{app::JobOutcome::retry, "emu_ingest: baza"};
        }
        const emu::NeededItem& item = *next;
        const auto t0 = std::chrono::steady_clock::now();
        const archive::ArchiveExtractor extractor(exe_dir() / "es-extract.exe");
        auto r = emu::package_item(db, content, extractor, emu_catalog, emu_downloads,
                                   emu_downloads.parent_path() / "work", item, now());
        if (!r && requested && item.core != emu::kCapsimg) {
            return {app::JobOutcome::retry, "emu_ingest: " + r.error()};
        }
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - t0;
        const std::string name = item_name(item);
        std::cerr << std::format("es-server: pakiet {}: {} ({:.1f} s)\n", name,
                                 r ? *r : "blad — " + r.error(), took.count());
        done->insert(name);
        if (!c.set_done_items(*done) || !c.set_progress(items_done(*items, *done), total)) {
            return {app::JobOutcome::retry, "emu_ingest: baza"};
        }
        return {app::JobOutcome::more, {}};
    }

    storage::SecretValue igdb_secret() const {  // „id:secret”; puste = niepełny klucz
        const auto id = secrets.get(api::to_string(api::SecretName::igdb_client_id));
        const auto secret = secrets.get(api::to_string(api::SecretName::igdb_client_secret));
        return id && secret
                   ? storage::SecretValue(std::string(id->reveal()) + ":" + std::string(secret->reveal()))
                   : storage::SecretValue();
    }

    emu::IgdbCovers igdb_covers() {
        if (!imgdec) {
            return {};
        }
        return {&media_store, [this](const std::string& url) -> imgdec::MediaResult<imgdec::ReencodedImage> {
                    net::PublicRequest req;
                    req.url = url;
                    const auto res = stopping
                                         ? net::NetResult<net::Response>(std::unexpected(net::NetError{}))
                                         : igdb_images->send(req);
                    const auto fail = [](imgdec::MediaErrc code) {
                        return std::unexpected(imgdec::MediaError{code, "grafika z IGDB"});
                    };
                    if (!res || res->result_int() != 200) {
                        const bool gone = res && (res->result_int() == 404 || res->result_int() == 410);
                        return fail(gone ? imgdec::MediaErrc::invalid : imgdec::MediaErrc::io_error);
                    }
                    const std::string& body = res->body();
                    const auto* data =
                        reinterpret_cast<const std::uint8_t*>(body.data());  // NOLINT(*-reinterpret-cast)
                    return imgdec->decode(std::span(data, body.size()), imgdec::DecodeRequest{1920, {}});
                }};
    }

    // Klucz z sejfu; zmieniony w panelu działa od następnej paczki.
    app::JobStep igdb_job(app::JobContext& c) {
        const catalog::ArtSend send = [this](const net::PublicRequest& r) -> net::NetResult<net::Response> {
            if (stopping) {
                return std::unexpected(net::NetError{});
            }
            return igdb_http->send(r);
        };
        if (storage::SecretValue key = igdb_secret(); key.empty()) {
            igdb_query = nullptr;
            igdb_key = {};
        } else if (!igdb_query || key.reveal() != igdb_key.reveal()) {
            igdb_query = catalog::igdb(key, send);
            igdb_key = std::move(key);
        }
        app::JobStep step = emu::igdb_step(c, db, igdb_query, send, now(), igdb_covers());
        if (step.outcome == app::JobOutcome::fatal && igdb_secret().reveal() != igdb_key.reveal()) {
            return {app::JobOutcome::more};  // klucz zmieniony w trakcie paczki: jeszcze raz, z nowym
        }
        return step;
    }

    // Sieć wydawców emulatorów bez blokady bazy; duże pliki zapisują postęp zadania `c` co sekundę.
    // `what`: początek nazwy etapu przed numerem pobieranej wersji.
    emu::EmuNet emu_net(app::JobContext& c, std::string what = "wersja") {
        emu::EmuNet net;
        const auto phase = std::make_shared<std::string>("download");
        net.found = [&c, phase, what = std::move(what)](const std::string& version) {
            *phase = what + " " + version;
            std::ignore = c.set_progress(0, 0, *phase);
        };
        net.send = [this](const net::PublicRequest& r) {
            return app::DbLock::unlocked([&] { return emu_http->send(r); });
        };
        net.send_to_file = [this, &c, phase](const net::PublicRequest& r, const std::filesystem::path& f,
                                             std::uint64_t max) {
            net::PublicRequest req = r;
            req.progress = [&c, phase, last = std::chrono::steady_clock::time_point{}](
                               std::uint64_t done, std::uint64_t total) mutable {
                const auto t = std::chrono::steady_clock::now();
                if (t - last < std::chrono::seconds(1)) {
                    return;
                }
                last = t;
                app::DbLock::relocked([&] {
                    std::ignore = c.set_progress(static_cast<std::int64_t>(done),
                                                 static_cast<std::int64_t>(total), *phase);
                });
            };
            return app::DbLock::unlocked([&] { return emu_http->send_to_file(req, f, max); });
        };
        return net;
    }

    // `dat_load` (6b-10c): nazwy gier z automatów, potem skan, który je zapisze w bibliotece.
    app::JobStep arcade_index_step(app::JobContext& c) {
        const archive::ArchiveExtractor extractor(exe_dir() / "es-extract.exe");
        const auto r = emu::refresh_arcade_index(db, emu_net(c), extractor, emu_downloads / "arcade", now());
        if (!r) {
            return {app::JobOutcome::retry, "dat_load: " + r.error()};
        }
        if (stopping) {  // jedna z list mogła się nie pobrać, a wynik częściowy to sukces
            return {app::JobOutcome::retry, "dat_load: przerwane"};
        }
        std::cerr << "es-server: lista gier z automatów: " << *r << '\n';
        if (!queue_now(jobs, api::ServerJobKind::rom_index, now())) {
            return {app::JobOutcome::retry, "dat_load: baza"};
        }
        return {};
    }

    bool enqueue_rom(std::int64_t variant, int priority) {
        const auto id =
            jobs.enqueue(api::ServerJobKind::rom_index, emu::rom_job_target(variant), priority, now(), now());
        return id && jobs.raise_priority(*id, priority);  // czekało odświeżanie po skanie
    }

    // `rom_index` z celem `variant:<id>` (6b-10b): sumy plików jednej wersji i pakiet `rom:<id>`.
    app::JobStep rom_package_step(app::JobContext& c, std::int64_t variant) {
        const auto r = rom_packager->step(variant, now(), kRomStep);
        if (!r) {
            return {app::JobOutcome::fatal, "rom_index: " + r.error()};
        }
        std::ignore =
            c.set_progress(static_cast<std::int64_t>(r->done), static_cast<std::int64_t>(r->total), "chunks");
        return {r->finished ? app::JobOutcome::done : app::JobOutcome::more};
    }

    // `rom_index` (6b-4, 6b-5): jeden korzeń na krok — szybki skan (listing katalogów, gry, systemy), bez
    // czytania plików i bez sum kontrolnych (jak EmustartNXT). Między korzeniami idą inne zadania, a
    // zamknięcie serwera czeka najwyżej na jeden skan.
    app::JobStep rom_index_step(app::JobContext& c) {
        const std::string& target = c.job().target;
        const std::string only = target.starts_with(emu::kSystemScanTarget)
                                     ? target.substr(emu::kSystemScanTarget.size())
                                     : std::string();
        const bool forget = target.starts_with(emu::kForgetMissingTarget);
        const std::string root = forget ? target.substr(emu::kForgetMissingTarget.size()) : target;
        std::vector<std::pair<std::int64_t, std::string>> roots;
        {
            auto st = db.prepare("SELECT id, path FROM library_roots WHERE kind = 'roms' ORDER BY id");
            if (!st) {
                return {app::JobOutcome::fatal, "rom_index: prepare failed"};
            }
            while (true) {
                const auto row = st->step();
                if (!row || !*row) {
                    break;
                }
                if (target.empty() || !only.empty() || root == std::to_string(st->column_int(0))) {
                    roots.emplace_back(st->column_int(0), st->column_text(1));
                }
            }
        }
        auto done = c.done_items();  // identyfikatory folderów; `!` = któryś się nie udał
        if (!done) {
            return {app::JobOutcome::retry, "rom_index: baza"};
        }
        bool failed = done->contains("!");
        const auto next = std::ranges::find_if(
            roots, [&](const auto& r) { return !done->contains(std::to_string(r.first)); });
        if (next == roots.end()) {
            const auto cats = load_arcade_categories_for(catalog_dir);
            if (!emu::apply_arcade_categories(db, cats)) {
                return {app::JobOutcome::retry, "rom_index: kategorie arcade"};
            }
            std::ignore = infra::SettingsStore(db).set_text(kArcadeCatKey, cats.signature);
            // Priorytet niższy od wszystkich: pierwsze liczenie trwa godzinami, a zadanie wraca do kolejki ze
            // starym terminem, więc przy równym wyprzedzałoby skan, sprzątanie i pobieranie GOG.
            rom_packager->restart_checksums();
            if (!jobs.enqueue(api::ServerJobKind::rom_index, "checksums", -1, now(), now())) {
                return {app::JobOutcome::retry, "rom_index: sumy plików"};
            }
            const auto due = emu::arcade_index_due(db, now());
            if (!due || (*due && !jobs.enqueue(api::ServerJobKind::dat_load, "arcade", 0, now(), now()))) {
                return {app::JobOutcome::retry, "rom_index: lista gier z automatów"};
            }
            if (!queue_now(jobs, api::ServerJobKind::launchbox_sync, now()) ||
                !queue_now(jobs, api::ServerJobKind::description_resolve, now(), emu::kIgdbTarget)) {
                return {app::JobOutcome::retry, "rom_index: opisy gier"};
            }
            // Nowa platforma dostaje emulator od razu, a nie przy codziennym sprawdzeniu.
            const auto items = emu::needed_items(db, emu_catalog);
            const auto missing = items ? emu::any_item_missing(db, *items) : std::unexpected(items.error());
            if (!missing || (*missing && !queue_now(jobs, api::ServerJobKind::emu_check, now()))) {
                return {app::JobOutcome::retry, "rom_index: emulatory nowych platform"};
            }
            if (failed) {
                return {app::JobOutcome::fatal,
                        "skan ROM-ów: folder biblioteki niedostępny, resztę przeskanowano"};
            }
            return {app::JobOutcome::done};
        }
        const auto [rid, rpath] = *next;
        // Suma z poprzedniego skanu daje pasek i czas do końca; po jej przekroczeniu (nowe pliki) sama
        // liczba.
        const std::int64_t before = emu::known_files(db, rid, only);
        std::ignore = c.set_progress(0, before, "scan");
        const auto res = emu::scan_rom_root(
            db, rid, common::path_of(rpath), systems, now(),
            [&c, before](std::uint64_t seen) {
                const auto n = static_cast<std::int64_t>(seen);
                app::DbLock::relocked(
                    [&] { std::ignore = c.set_progress(n, n < before ? before : 0, "scan"); });
            },
            [](const std::function<void()>& fn) { app::DbLock::unlocked(fn); }, only, forget);
        if (!res) {
            std::cerr << "es-server: " << res.error() << '\n';  // reszta folderów i tak się przeskanuje
            failed = true;
        } else {
            if (res->unreadable > 0) {
                std::cerr << "es-server: skan ROM-ów: nieczytelne foldery: " << res->unreadable
                          << ", nic nie usunięto z listy: " << rpath << '\n';
            }
            std::ignore = c.set_progress(static_cast<std::int64_t>(res->paths_seen),
                                         static_cast<std::int64_t>(res->paths_seen), "scan");
        }
        done->insert(std::to_string(rid));
        if (failed) {
            done->insert("!");
        }
        if (!c.set_done_items(*done)) {
            return {app::JobOutcome::fatal, "rom_index: checkpoint"};
        }
        return {app::JobOutcome::more};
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

namespace {

// 5d-20: baza wczytana przed panelem i zadaniami (prośba użytkownika 2026-12-22: po starcie panel był długo
// pusty — pierwsze zapytania czytały strony z macierzy HDD zajętej pobieraniem). Plik bazy (i dziennik WAL)
// czytany po kolei do pamięci systemu, potem tabele chunków przeglądane do pamięci podręcznej SQLite.
// Komunikat w oknie serwera.
// Rozmiar pliku przez strumień (`std::filesystem::file_size` daje fałszywy alarm clang-tidy w MSVC); -1 =
// brak.
std::streamoff stream_size(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    return in ? static_cast<std::streamoff>(in.tellg()) : -1;
}

// 5d-23: baza w `db_dir` (osobna macierz). Pierwszy start z `db_dir`: baza z `data_dir` przenoszona — kopie
// pod nazwą tymczasową, sprawdzenie rozmiaru, zapis na nośnik, zmiana nazw, dopiero potem usunięcie starych
// (inny wolumin: bez zwykłego `rename`). `server.sqlite` w nowym miejscu znaczy „komplet”, więc dostaje nazwę
// ostatni: przerwanie wcześniej = następny start przenosi od nowa. `-shm` SQLite odtwarza z `-wal`.
std::expected<std::filesystem::path, std::string> database_file(const ServerConfig& cfg) {
    std::filesystem::path old_file = cfg.data_dir / "server.sqlite";
    if (!cfg.db_dir || *cfg.db_dir == cfg.data_dir) {
        return old_file;
    }
    std::filesystem::path file = *cfg.db_dir / "server.sqlite";
    std::error_code ec;
    std::filesystem::create_directories(*cfg.db_dir, ec);
    if (ec) {
        return std::unexpected("nie można utworzyć " + common::utf8_of(*cfg.db_dir) + ": " +
                               common::error_text(ec));
    }
    if (std::filesystem::exists(file, ec) || !std::filesystem::exists(old_file, ec)) {
        return file;  // już przeniesiona albo nowa baza
    }
    std::cerr << "es-server: przenosze baze danych z " << common::utf8_of(cfg.data_dir) << " do "
              << common::utf8_of(*cfg.db_dir) << '\n';
    const std::array<std::string, 2> suffixes{"-wal", ""};  // kolejność istotna: baza ostatnia
    for (const std::string& suf : suffixes) {
        const std::filesystem::path from = old_file.native() + std::filesystem::path(suf).native();
        const std::filesystem::path tmp =
            file.native() + std::filesystem::path(suf + ".przenoszenie").native();
        if (!std::filesystem::exists(from, ec)) {
            // Resztki przerwanej próby nie mogą trafić do nowej bazy (obcy dziennik).
            std::filesystem::remove(tmp, ec);
            std::filesystem::remove(file.native() + std::filesystem::path(suf).native(), ec);
            continue;
        }
        std::filesystem::copy_file(from, tmp, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec || stream_size(tmp) != stream_size(from) || !infra::flush_file(tmp)) {
            std::filesystem::remove(tmp, ec);
            return std::unexpected("przeniesienie bazy: kopia " + common::utf8_of(from) + " nieudana");
        }
    }
    for (const std::string& suf : suffixes) {  // komplet skopiowany: dopiero teraz nazwy docelowe
        const std::filesystem::path tmp =
            file.native() + std::filesystem::path(suf + ".przenoszenie").native();
        if (std::filesystem::exists(tmp, ec)) {
            std::filesystem::rename(tmp, file.native() + std::filesystem::path(suf).native(), ec);
            if (ec) {
                return std::unexpected("przeniesienie bazy: " + common::error_text(ec));
            }
        }
    }
    for (const char* suf : {"", "-wal", "-shm"}) {
        std::filesystem::remove(old_file.native() + std::filesystem::path(suf).native(), ec);
    }
    std::cerr << "es-server: baza danych przeniesiona do " << common::utf8_of(file) << '\n';
    return file;
}

std::uint64_t size_of(const std::filesystem::path& file) {
    // Bez otwierania pliku: `make_backup` kasuje i przenosi te same pliki w innym wątku.
    WIN32_FILE_ATTRIBUTE_DATA d{};
    return GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &d) == 0
               ? 0
               : (std::uint64_t{d.nFileSizeHigh} << 32U) | d.nFileSizeLow;
}

// 7-23: po nagłym wyłączeniu baza jest sprawdzana, a uszkodzona wraca z kopii — tylko za zgodą użytkownika.
std::expected<void, std::string> recover_database(const infra::BackupSource& source,
                                                  const ServerOptions& options, bool unclean) {
    const std::filesystem::path& file = source.db_file;
    if (auto r = infra::finish_restore(file); !r) {
        return r;
    }
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return {};
    }
    std::expected<std::optional<std::string>, std::string> damage;
    if (const bool newer = infra::newer_than_program(file); newer) {
        damage = std::optional<std::string>("zmieniła ją nowsza wersja serwera, a ta jej nie otworzy");
    } else if (unclean) {
        std::cerr << "es-server: poprzednio serwer został nagle wyłączony, sprawdzam bazę danych — czekaj\n";
        std::atomic<std::uint64_t> done{0};
        std::atomic<bool> read{false};
        const std::uint64_t whole = size_of(file) + size_of(std::filesystem::path(file.native() + L"-wal"));
        const StartProgress progress([&done, &read, whole] {
            return read ? StepState{"sprawdzanie bazy"} : StepState{"wczytywanie bazy", done, whole};
        });
        infra::read_through(file, done);
        read = true;
        damage = infra::database_damage(file, true);
    } else {
        damage = infra::database_damage(file, false);
    }
    if (!damage) {
        return std::unexpected("sprawdzenie bazy: " + damage.error());
    }
    if (!*damage) {
        if (unclean) {
            std::cerr << "es-server: baza danych jest sprawna\n";
        }
        return {};
    }
    std::cerr << "es-server: bazy danych nie da się użyć: " << **damage << '\n';
    std::optional<std::string> name;
    {
        const StartProgress progress([] { return StepState{"szukanie sprawnej kopii bazy"}; });
        name = infra::stage_backup(source.local_dir, file);
    }
    if (!name) {
        return std::unexpected("bazy danych nie da się użyć (" + **damage + "), a w " +
                               common::utf8_of(source.local_dir) + " nie ma sprawnej kopii");
    }
    // Po nieudanej aktualizacji wraca kopia, którą nowa wersja zrobiła tuż przed zmianą układu: bez pytania,
    // bo serwer bez okna nie miałby kto odpowiedzieć.
    // Starsza kopia oznacza utratę zmian, więc o nią zawsze pytamy.
    const std::int64_t made = infra::backup_time(*name).value_or(0);
    const bool after_update = options.failed_update && infra::newer_than_program(file) &&
                              options.update_started > 0 && made / 1000 >= options.update_started / 1000;
    if (!after_update && (!options.confirm_restore || !options.confirm_restore({**damage, *name, made}))) {
        infra::drop_staged_backup(file);
        return std::unexpected("bazy danych nie da się użyć (" + **damage + "); kopia " + *name +
                               " nie została przywrócona");
    }
    return infra::restore_staged_backup(file);
}

void warm_database(infra::Database& db, const std::filesystem::path& file) {
    // Rozmiar przez strumień: `std::filesystem::file_size` daje fałszywy alarm analizatora clang-tidy w MSVC.
    std::ifstream probe(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = probe ? static_cast<std::streamoff>(probe.tellg()) : 0;
    probe.close();
    std::cerr << "es-server: wczytuje baze danych (" << (size > 0 ? size >> 20U : 0)
              << " MB) — czekaj, panel administratora uruchomi sie po wczytaniu\n";
    const auto t0 = std::chrono::steady_clock::now();
    std::atomic<std::uint64_t> done{0};
    std::atomic<bool> read{false};
    const std::uint64_t whole = size_of(file) + size_of(std::filesystem::path(file.native() + L"-wal"));
    std::optional<StartProgress> progress;
    progress.emplace([&done, &read, whole] {
        return read ? StepState{"przegląd tabel bazy"} : StepState{"wczytywanie bazy", done, whole};
    });
    infra::read_through(file, done);
    read = true;
    // Przegląd tabel, które pobieranie GOG zapisuje przy każdej paczce (indeksy z losowym kluczem).
    for (const db::Sql& q : infra::kChunkWarmQueries) {
        if (auto r = db.query_text(q); !r) {
            std::cerr << "es-server: wczytanie bazy: " << r.error().message << '\n';
        }
    }
    std::ignore = db.query_text("SELECT count(*) FROM gog_products");
    progress.reset();
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::cerr << std::format("es-server: baza danych wczytana w {:.1f} s\n",
                             static_cast<double>(ms) / 1000.0);
}

// Pomiar kroku, który na zajętym dysku potrafi trwać minuty.
template <class F>
auto timed(std::string_view what, F&& step) {
    const auto t0 = common::diag::Clock::now();
    auto r = std::forward<F>(step)();
    if (const auto ms = common::diag::ms_since(t0); ms > 1000) {
        common::diag::line("dysk bazy: " + std::string(what) + " " + std::to_string(ms) + " ms");
    }
    return r;
}

// Własne połączenie: `PASSIVE` nie blokuje zapisujących ani czytających. Przy ciągłych zapisach nigdy nie
// dogania końca, więc za duży dziennik opróżnia `TRUNCATE`: blokuje zapis tylko na dopisaną w tym czasie
// resztę. Zmiany z klientów i panelu (`unsaved`) idą na nośnik w ok. sekundę, bez blokady bazy (7-23).
void checkpoint_loop(const std::stop_token& st, const std::filesystem::path& file, milliseconds every,
                     std::atomic<bool>& unsaved) {
    constexpr std::uint64_t kLongJournal = std::uint64_t{256} << 20U;
    const std::filesystem::path journal = file.native() + L"-wal";
    std::optional<infra::Database> db;
    std::mutex mu;
    std::condition_variable_any cv;
    std::unique_lock lock(mu);
    auto next = std::chrono::steady_clock::now() + every;
    while (!st.stop_requested()) {
        std::ignore = cv.wait_for(lock, st, std::min(every, milliseconds(1000)), [] { return false; });
        if (st.stop_requested()) {
            return;
        }
        if (unsaved.exchange(false) &&
            !timed("zapis dziennika", [&] { return infra::flush_file(journal); })) {
            std::cerr << "es-server: dziennik bazy: zapis na nośnik nie powiódł się\n";
        }
        if (std::chrono::steady_clock::now() < next) {
            continue;
        }
        next = std::chrono::steady_clock::now() + every;
        if (!db) {
            auto opened = infra::Database::open(file);
            if (!opened) {
                std::cerr << "es-server: dziennik bazy w tle: " << opened.error().message << '\n';
                continue;  // do następnej próby zostaje granica `wal_autocheckpoint`
            }
            db.emplace(std::move(*opened));
        }
        auto r =
            timed("przenoszenie dziennika", [&] { return db->query_text("PRAGMA wal_checkpoint(PASSIVE)"); });
        if (r && size_of(journal) > kLongJournal) {
            r = timed("opróżnianie dziennika",
                      [&] { return db->query_text("PRAGMA wal_checkpoint(TRUNCATE)"); });
        }
        if (!r) {
            std::cerr << "es-server: dziennik bazy w tle: " << r.error().message << '\n';
        }
    }
}

}  // namespace

std::expected<std::unique_ptr<Server>, std::string> Server::start(const ServerConfig& cfg,
                                                                  const ServerOptions& options) {
    std::error_code ec;
    std::filesystem::create_directories(cfg.data_dir / "tls", ec);
    if (ec) {
        return std::unexpected("nie można utworzyć " + common::utf8_of(cfg.data_dir) + ": " +
                               es::common::error_text(ec));
    }
    // 5d-17: `open_and_migrate` — tożsamość i wersja przed zmianą pliku, WAL, `synchronous=NORMAL`, pamięć
    // podręczna 64 MiB (jak klient i ARCHITECTURE). Wcześniej `open` + `migrate`: tryb dziennika DELETE z
    // pełnym fsync, każda transakcja kilka zapisów na macierz HDD (log 2026-12-22: zapis rekordów 24 ms na
    // chunk).
    auto marker = infra::RunMarker::acquire(cfg.data_dir);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    const auto db_file = database_file(cfg);
    if (!db_file) {
        return std::unexpected("baza: " + db_file.error());
    }
    const infra::BackupSource backup_source{*db_file, options.config_path, cfg.data_dir / "backup"};
    if (auto r = recover_database(backup_source, options, marker->unclean()); !r) {
        return std::unexpected(r.error());
    }
    marker->data_ok();
    // 6b-17: zmiana układu bazy tylko z kopią poprzedniego (starsza wersja serwera nowego nie otworzy).
    if (const auto version = infra::read_file_version(*db_file);
        version && *version && **version > 0 &&
        **version < infra::latest_version(infra::server_migrations())) {
        std::cerr << "es-server: nowa wersja bazy danych, najpierw kopia zapasowa — czekaj\n";
        const auto part = backup_source.local_dir / "server.sqlite.tmp";
        const auto zip = backup_source.local_dir / "kopia.zip.tmp";
        const std::uint64_t whole = size_of(*db_file);
        const auto journal = backup_source.local_dir / "server.sqlite.tmp-journal";
        const StartProgress progress([part, journal, zip, whole] {
            std::error_code none;
            if (std::filesystem::exists(zip, none)) {
                return StepState{"pakowanie kopii bazy"};
            }
            // SQLite trzyma dziennik obok pliku tylko w trakcie kopiowania; potem kopia jest sprawdzana.
            const std::uint64_t copied = size_of(part);
            if (copied > 0 && !std::filesystem::exists(journal, none)) {
                return StepState{"sprawdzanie kopii bazy"};
            }
            return copied > 0 ? StepState{"kopia bazy", copied, whole} : StepState{"wczytywanie bazy"};
        });
        if (auto made = infra::make_backup(backup_source, options.now ? options.now() : system_now());
            !made) {
            return std::unexpected("kopia zapasowa przed zmianą bazy: " + made.error());
        }
    }
    auto db = infra::open_and_migrate(*db_file);
    if (!db) {
        return std::unexpected("baza: " + db.error().message);
    }
    // 5d-18: pamięć podręczna bazy serwera do 2 GiB (limit, rośnie z użyciem; maszyna serwera: 24 GB RAM,
    // decyzja użytkownika 2026-12-22). Tabele chunków (~350 MB przy 1 mln chunków) w pamięci: zapis rekordu
    // nie czyta stron z macierzy HDD zajętej zapisem chunków (log: 24–42 ms na chunk przy 64 MiB).
    if (auto cache = db->execute("PRAGMA cache_size = -2097152"); !cache) {
        return std::unexpected("baza: " + cache.error().message);
    }
    // 5d-25: domyślnie każde zatwierdzenie po 1000 stron przenosi dziennik do losowych miejsc pliku bazy i
    // pobieranie na to czeka (log 2026-12-23: 3–7 s na paczkę). Robi to `checkpoint_loop`; tu tylko górna
    // granica dziennika (262144 strony = 1 GiB), gdy wątek nie nadąża.
    if (auto limit = db->execute("PRAGMA wal_autocheckpoint = 262144"); !limit) {
        return std::unexpected("baza: " + limit.error().message);
    }
    warm_database(*db, *db_file);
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

    if (options.schedule_maintenance) {
        // Nowe reguły rozpoznawania: pliki już są, więc bez skanu gry z nich nie pojawiłyby się do jutra.
        infra::SettingsStore settings(*db);
        infra::JobStore store(*db);
        const auto scanned = settings.text(kRomRulesKey);
        const std::string rules = std::to_string(emu::kRomRulesRev);
        const std::int64_t at = options.now ? options.now() : system_now();
        if (!scanned || (*scanned != rules && (!queue_now(store, api::ServerJobKind::rom_index, at) ||
                                               !settings.set_text(kRomRulesKey, rules)))) {
            return std::unexpected("baza: skan ROM-ów po zmianie reguł");
        }
    }

    const bool unclean = marker->unclean();
    auto impl = std::make_unique<Impl>(std::move(*marker), cfg, options, std::move(*db), std::move(*secrets),
                                       std::move(*tls), std::move(*id));
    Impl* raw = impl.get();
    if (options.schedule_maintenance) {
        const auto cats = load_arcade_categories_for(raw->catalog_dir);
        infra::SettingsStore settings(raw->db);
        const auto had_sig = settings.text(kArcadeCatKey);
        if ((had_sig && *had_sig != cats.signature) || (!had_sig && !cats.signature.empty())) {
            if (!emu::apply_arcade_categories(raw->db, cats) ||
                !settings.set_text(kArcadeCatKey, cats.signature)) {
                return std::unexpected("baza: kategorie arcade po zmianie catver");
            }
        }
    }
    // Nowe wersje programów od razu, bez czekania na dobowy termin. Tak samo opisy: nowa wersja serwera może
    // inaczej dopasowywać gry, a bez zmian zadanie kończy się od razu.
    if (options.schedule_maintenance &&
        (!queue_now(raw->jobs, api::ServerJobKind::client_release_check, raw->now()) ||
         !queue_now(raw->jobs, api::ServerJobKind::launchbox_sync, raw->now()))) {
        return std::unexpected("baza: zadania po starcie");
    }
    // Nowa wersja może znać więcej emulatorów i rdzeni: lista od razu, a nie o dobowej porze.
    if (options.schedule_maintenance) {
        infra::SettingsStore settings(raw->db);
        const auto checked = settings.text(kEmuCheckedKey);
        if (!checked || (*checked != common::kVersion &&
                         // Przerwane w połowie zaczyna od początku: jego pozycje są ze starej listy.
                         (!raw->db.execute("DELETE FROM job_checkpoints WHERE job_id IN (SELECT id FROM jobs "
                                           "WHERE kind = 'emu_check' AND target = '')") ||
                          !queue_now(raw->jobs, api::ServerJobKind::emu_check, raw->now()) ||
                          !settings.set_text(kEmuCheckedKey, std::string(common::kVersion))))) {
            return std::unexpected("baza: sprawdzenie emulatorów po zmianie wersji");
        }
    }
    if (unclean) {
        const auto recheck = impl->content.recheck_last_gog_chunks(kUnsafeWindowMs);
        if (!recheck || (*recheck > 0 && options.schedule_maintenance &&
                         !queue_now(impl->jobs, api::ServerJobKind::gog_verify, impl->now()))) {
            return std::unexpected("baza: ponowne sprawdzenie ostatnich plików gier");
        }
        std::cerr << "es-server: pliki gier do ponownego sprawdzenia: " << *recheck << '\n';
    }
    auto server = http::TlsServer::start(raw->listen_options(cfg), *impl->dispatcher, *impl->hub);
    if (!server) {
        return std::unexpected("nasłuch: " + server.error());
    }
    {
        const app::DbLock lock(impl->hub->db_mutex());  // żądania już przychodzą, a strona czyta `server`
        impl->server = std::move(*server);
    }

    auto backup_folder = infra::SettingsStore(impl->db).text(infra::kBackupFolderKey);
    if (!backup_folder) {
        return std::unexpected("baza: " + backup_folder.error().message);
    }
    infra::BackupSource with_saves = backup_source;
    with_saves.saves_dir = cfg.data_dir / "saves";
    with_saves.saves_name = "zapisy-" + impl->server_id.substr(0, 8);
    impl->backup = std::make_unique<infra::DbBackup>(
        std::move(with_saves),
        *backup_folder ? std::optional(common::path_of(**backup_folder)) : std::nullopt,
        [raw] { return raw->now(); }, infra::DbBackup::Options{});

    if (options.admin_pipe) {
        impl->admin = std::make_unique<app::AdminService>(
            impl->accounts, *impl->auth, impl->secrets, impl->jobs,
            app::AdminConfig{
                impl->server_id,
                impl->tls.spki_sha256,
                [raw](std::string_view code) { return raw->enroll_uri(code); },
                {api::ServerJobKind::gc, api::ServerJobKind::gog_verify, api::ServerJobKind::rom_index,
                 api::ServerJobKind::emu_check, api::ServerJobKind::emu_ingest,
                 api::ServerJobKind::launchbox_sync, api::ServerJobKind::client_release_check,
                 api::ServerJobKind::description_resolve},  // obsługa w `executor`
                cfg.data_dir},
            [raw] { return raw->now(); });
        impl->admin->set_backup(impl->backup.get());
        impl->admin->set_content(&impl->content);
        impl->admin_dispatcher = std::make_unique<http::AdminDispatcher>(
            *impl->admin, impl->gog_auth.get(), impl->gog_sync.get(), impl->gog_verify.get(), &impl->media);
        impl->emulator_admin =
            std::make_unique<emu::EmulatorAdmin>(impl->db, impl->content, impl->jobs, impl->emu_catalog,
                                                 impl->emu_downloads, [raw] { return raw->now(); });
        impl->admin_dispatcher->set_emulators(impl->emulator_admin.get());
        impl->admin_dispatcher->set_portal(impl->portal.get());
        impl->admin_dispatcher->set_server_control(
            [raw, cfg_path = options.config_path]() -> std::expected<std::string, std::string> {
                if (cfg_path.empty()) {
                    return std::unexpected("brak ścieżki pliku konfiguracji");
                }
                auto loaded = load_config(cfg_path);
                if (!loaded) {
                    return std::unexpected(loaded.error());
                }
                if (auto r = raw->relisten(*loaded); !r) {
                    return std::unexpected(r.error());
                }
                return "Przeładowano konfigurację (nasłuchów: " +
                       std::to_string(raw->server->bound().size()) + ")";
            },
            options.on_restart_requested);
        if (options.on_update_requested && !options.update_files.empty()) {
            impl->admin_dispatcher->set_update_control(
                [raw, failed = options.failed_update] { return raw->update_info(failed); },
                [raw, options] { return raw->install_update(options); });
        }
        if (!options.config_path.empty()) {
            impl->admin_dispatcher->set_listen_control(
                [raw] { return raw->listen_info(); },
                [raw, file = options.config_path](const api::ServerListenChange& c) {
                    return raw->set_listen(file, c);
                });
        }
        admin_ipc::ServerOptions po;
        po.pipe_name = *options.admin_pipe;
        po.console_session = options.admin_console_session;
        po.events = [raw](admin_ipc::EventsChannel& channel) {
            serve_panel(*raw->hub, channel, [raw] { return raw->now(); });
        };
        auto pipe = admin_ipc::PipeServer::start(
            std::move(po), [raw](const admin_ipc::Request& req, const admin_ipc::LocalCaller& caller) {
                const app::DbLock lock(raw->hub->db_mutex());
                auto res = raw->admin_dispatcher->handle(req, "local:" + caller.sid);
                if (req.method() != boost::beast::http::verb::get) {
                    raw->unsaved = true;
                }
                return res;
            });
        if (!pipe) {
            impl->server->stop();
            return std::unexpected("panel lokalny (named pipe): " + pipe.error().message);
        }
        impl->pipe = std::move(*pipe);
    }
    impl->job_thread = std::jthread([raw](const std::stop_token& st) { raw->run_jobs(st); });
    impl->checkpoint_thread =
        std::jthread([raw, file = *db_file, every = options.checkpoint_every](const std::stop_token& st) {
            checkpoint_loop(st, file, every, raw->unsaved);
        });
    return std::unique_ptr<Server>(new Server(std::move(impl)));
}

void Server::stop() noexcept {
    if (!impl_) {
        return;
    }
    if (impl_->job_thread.joinable()) {
        impl_->job_thread.request_stop();
        impl_->stopping = true;
        for (const auto* http : {&impl_->emu_http, &impl_->igdb_http, &impl_->igdb_images, &impl_->gog_http,
                                 &impl_->gog_cdn, &impl_->gog_images}) {
            if (*http) {
                (*http)->cancel();
            }
        }
        impl_->job_thread.join();
    }
    if (impl_->checkpoint_thread.joinable()) {
        impl_->checkpoint_thread.request_stop();
        impl_->checkpoint_thread.join();
    }
    if (impl_->gog_ingest) {
        impl_->gog_ingest->join_pending();
    }
    if (impl_->pipe) {
        impl_->pipe->stop();
    }
    impl_->backup.reset();  // po panelu, który z niego korzysta; przerywa trwającą kopię
    if (impl_->server) {
        impl_->server->stop();
    }
}

std::vector<boost::asio::ip::tcp::endpoint> Server::bound() const {
    return impl_->server->bound();
}

std::optional<std::string> Server::activity_text() const {
    const auto a = impl_ ? impl_->executor.activity() : std::nullopt;
    if (!a) {
        return std::nullopt;
    }
    std::string out(api::job_kind_text(a->kind));
    if (!a->target.empty()) {
        out += ' ' + a->target;
    }
    if (!a->phase.empty()) {
        out += " — ";
        out += api::job_phase_text(a->phase);
    }
    if (a->total > 0) {
        out += ' ' + std::to_string(std::clamp<std::int64_t>(a->done * 100 / a->total, 0, 100)) + '%';
    }
    return out;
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
