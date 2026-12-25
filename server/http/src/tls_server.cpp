#include "es/srv/http/tls_server.hpp"

#include "es/common/diag.hpp"
#include "es/common/error_text.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/http/web_portal.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/buffer_body.hpp>
#include <boost/beast/http/error.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/serializer.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <openssl/ssl.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

namespace es::srv::http {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace ssl = asio::ssl;
namespace common = es::common;
using asio::awaitable;
using asio::ip::tcp;
namespace websocket = beast::websocket;
using TlsStream = beast::ssl_stream<beast::tcp_stream>;
using WsStream = websocket::stream<TlsStream>;
using SteadyClock = std::chrono::steady_clock;
constexpr auto kTuple = asio::as_tuple(asio::use_awaitable);
constexpr std::string_view kEventsPath = "/api/v1/events";

namespace {

Response problem(api::ErrorCode code, int status = 0) {
    api::Problem p = api::make_problem(code);
    if (status != 0) {
        p.status = status;
    }
    Response res{static_cast<bhttp::status>(p.status), 11};
    res.set(bhttp::field::content_type, "application/problem+json");
    res.body() = api::to_json(p);
    res.keep_alive(false);
    res.prepare_payload();
    return res;
}

// Adres do limitów i blokad. IPv6: sieć /64, bo jeden gość dostaje ich całą pulę adresów.
std::string limit_addr(const asio::ip::address& peer) {
    if (peer.is_v4() || peer.is_loopback()) {
        return peer.to_string();
    }
    auto bytes = peer.to_v6().to_bytes();
    std::fill(bytes.begin() + 8, bytes.end(), std::uint8_t{0});
    return asio::ip::address_v6(bytes).to_string();
}

// Adres gościa tunelu; nullopt = żądanie nie przyszło tunelem.
std::optional<std::string> tunnel_guest(const bhttp::request_header<>& req, const std::string& tunnel_host) {
    if (tunnel_host.empty() || host_without_port(req[bhttp::field::host]) != tunnel_host ||
        req.count("CF-Connecting-IP") != 1) {
        return std::nullopt;
    }
    boost::system::error_code ec;
    const auto ip = asio::ip::make_address(std::string_view(req["CF-Connecting-IP"]), ec);
    return ec ? std::nullopt : std::optional(limit_addr(normalize(ip)));
}

app::UnixMs wall_now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

// Liczniki strefy publicznej (ADR 0007): połączenia łącznie i na adres, żądania na sekundę na adres.
class PublicGate {
public:
    explicit PublicGate(PublicLimits limits) : limits_(limits) {}

    // `shared`: połączenie tunelu niesie wielu gości, więc obowiązuje je tylko limit łączny.
    bool enter(const std::string& addr, bool shared) {
        const std::lock_guard lock(mu_);
        const auto it = per_addr_.find(addr);
        if (total_ >= limits_.max_connections ||
            (!shared && it != per_addr_.end() && it->second >= limits_.max_per_address)) {
            return false;
        }
        ++total_;
        ++per_addr_[addr];
        return true;
    }
    void leave(const std::string& addr) {
        const std::lock_guard lock(mu_);
        --total_;
        if (--per_addr_[addr] == 0) {
            per_addr_.erase(addr);
            rate_.erase(addr);  // limit na sekundę dotyczy otwartych połączeń; bez tego mapa rośnie bez końca
        }
    }
    bool allow_request(const std::string& addr) {
        const std::lock_guard lock(mu_);
        const auto second = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        if (rate_.size() > 4096) {  // adresy gości tunelu nie znikają z końcem połączenia
            std::erase_if(rate_, [second](const auto& e) { return e.second.first != second; });
        }
        auto& [window, count] = rate_[addr];
        if (window != second) {
            window = second;
            count = 0;
        }
        return ++count <= limits_.max_requests_per_second;
    }

private:
    PublicLimits limits_;
    std::mutex mu_;
    std::size_t total_ = 0;
    std::map<std::string, std::size_t> per_addr_;
    std::map<std::string, std::pair<std::int64_t, std::size_t>> rate_;
};

struct TlsServer::Impl {
    TlsServerOptions options;
    Dispatcher* dispatcher = nullptr;
    EventHub* hub = nullptr;
    ssl::context ctx{ssl::context::tls_server};
    std::unique_ptr<PublicGate> gate;
    // Za wszystkim, z czego korzystają korutyny połączeń: `~io_context` niszczy ich ramki, a te oddają
    // jeszcze miejsce w `gate`.
    asio::io_context ioc;
    std::vector<std::unique_ptr<tcp::acceptor>> acceptors;
    std::vector<tcp::endpoint> endpoints;
    std::vector<std::thread> threads;

    Response dispatch(const Request& req, const Context& ctx_, std::optional<FileSlice>& slice) {
        // Jedno połączenie SQLite: żądania po kolei; wolną pracę trasy wykonują w `DbLock::unlocked`.
        const app::DbLock lock(hub->db_mutex());
        try {
            return dispatcher->handle(req, ctx_, &slice);
        } catch (const std::exception&) {
            slice.reset();
            return problem(api::ErrorCode::internal);
        }
    }

    // Wycinek pliku po 1 MiB, poza blokadą bazy (ARCHITECTURE §5). `false`: połączenie do zamknięcia (błąd
    // zapisu albo odczytu po wysłaniu długości).
    static awaitable<bool> write_slice(TlsStream& stream, const Response& head, FileSlice& slice,
                                       std::chrono::milliseconds timeout) {
        constexpr std::uint64_t kBuffer = std::uint64_t{1} << 20U;
        bhttp::response<bhttp::buffer_body> res{head.result(), 11};
        for (const auto& field : head) {
            res.set(field.name_string(), field.value());
        }
        res.keep_alive(head.keep_alive());
        res.content_length(slice.length);
        bhttp::response_serializer<bhttp::buffer_body> sr{res};
        std::vector<char> buf(static_cast<std::size_t>(std::min(slice.length, kBuffer)));
        slice.file.in->seekg(static_cast<std::streamoff>(slice.offset));
        // Pierwszy zapis niesie nagłówek; pusty wycinek to sam nagłówek.
        std::uint64_t left = slice.length;
        do {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(left, buf.size()));
            if (n > 0 && !slice.file.in->read(buf.data(), static_cast<std::streamsize>(n))) {
                co_return false;
            }
            left -= n;
            res.body().data = n > 0 ? buf.data() : nullptr;
            res.body().size = n;
            res.body().more = left > 0;
            beast::get_lowest_layer(stream).expires_after(timeout);  // limit na porcję, nie na cały plik
            auto [ec, w] = co_await bhttp::async_write(stream, sr, kTuple);
            if (ec && ec != bhttp::error::need_buffer) {
                co_return false;
            }
        } while (left > 0);
        co_return true;
    }

    awaitable<void> maintenance_loop() {
        asio::steady_timer timer(ioc);
        for (;;) {
            timer.expires_after(options.maintenance_period);
            auto [ec] = co_await timer.async_wait(kTuple);
            if (ec) {
                co_return;
            }
            const std::lock_guard lock(hub->db_mutex());
            try {
                options.maintenance();
            } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): następny takt spróbuje znowu
            }
        }
    }

    awaitable<void> session(tcp::socket socket, api::NetworkZone zone) {
        boost::system::error_code ec;
        const tcp::endpoint remote = socket.remote_endpoint(ec);
        if (ec) {
            co_return;
        }
        const asio::ip::address peer = normalize(remote.address());
        if (zone == api::NetworkZone::private_ && !is_private_peer(peer)) {
            co_return;  // nasłuch prywatny przyjmuje tylko adresy sieci prywatnej (ADR 0007)
        }
        const bool is_public = zone == api::NetworkZone::public_;
        const std::string addr = is_public ? limit_addr(peer) : peer.to_string();
        const bool maybe_tunnel = is_public && peer.is_loopback() && !options.tunnel_host.empty();
        if (is_public && !gate->enter(addr, maybe_tunnel)) {
            co_return;
        }
        struct Leave {
            PublicGate* gate;
            const std::string* addr;
            ~Leave() {
                if (gate != nullptr) {
                    gate->leave(*addr);
                }
            }
        } leave{is_public ? gate.get() : nullptr, &addr};

        beast::ssl_stream<beast::tcp_stream> stream(beast::tcp_stream(std::move(socket)), ctx);
        beast::get_lowest_layer(stream).expires_after(options.handshake_timeout);
        auto [hs_ec] = co_await stream.async_handshake(ssl::stream_base::server, kTuple);
        if (hs_ec) {
            co_return;
        }
        beast::flat_buffer buffer;
        for (;;) {
            bhttp::request_parser<bhttp::string_body> parser;
            parser.header_limit(static_cast<std::uint32_t>(options.max_header_bytes));
            // Domyślny 1 MiB odrzuca żądanie już przy nagłówku; właściwy limit trasy jest ustawiany niżej.
            parser.body_limit(boost::none);
            beast::get_lowest_layer(stream).expires_after(options.idle_timeout);
            auto [h_ec, h_n] = co_await bhttp::async_read_header(stream, buffer, parser, kTuple);
            if (h_ec == bhttp::error::header_limit) {
                Response res = problem(api::ErrorCode::limit_exceeded, 431);
                co_await bhttp::async_write(stream, res, kTuple);
                break;
            }
            if (h_ec) {
                break;
            }
            Context context{zone, addr};
            if (maybe_tunnel) {
                context.peer_addr = tunnel_guest(parser.get(), options.tunnel_host).value_or(addr);
            }
            if (is_public && !gate->allow_request(context.peer_addr)) {
                Response res = problem(api::ErrorCode::rate_limited);
                co_await bhttp::async_write(stream, res, kTuple);
                break;
            }
            // Limit treści z tabeli tras, sprawdzany przed odczytem treści (413 bez czytania).
            bool known = false;
            const api::HttpMethod method = method_of(parser.get().method(), known);
            std::string_view target = parser.get().target();
            target = target.substr(0, target.find('?'));
            const bool is_events = target == kEventsPath;
            const auto route = known ? match_route(method, target) : std::nullopt;
            const WebPortal* portal = dispatcher->portal();
            const std::uint64_t limit = portal != nullptr && portal->handles(parser.get(), context)
                                            ? WebPortal::kMaxBody
                                        : route ? api::route(route->id).max_body
                                                : 0;
            if (parser.content_length() && *parser.content_length() > limit) {
                Response res = problem(api::ErrorCode::limit_exceeded);
                co_await bhttp::async_write(stream, res, kTuple);
                break;
            }
            parser.body_limit(limit);
            auto [b_ec, b_n] = co_await bhttp::async_read(stream, buffer, parser, kTuple);
            if (b_ec == bhttp::error::body_limit) {
                Response res = problem(api::ErrorCode::limit_exceeded);
                co_await bhttp::async_write(stream, res, kTuple);
                break;
            }
            if (b_ec) {
                break;
            }
            Request req = parser.release();
            if (is_events) {
                if (!websocket::is_upgrade(req)) {
                    Response res = problem(api::ErrorCode::bad_request);
                    co_await bhttp::async_write(stream, res, kTuple);
                    break;
                }
                co_await run_events(std::move(stream), std::move(req), context);
                co_return;
            }
            const bool keep_alive = req.keep_alive();
            const auto started = common::diag::Clock::now();
            const std::string what = common::diag::on() ? std::string(req.method_string()) + ' ' +
                                                              common::diag::address(req.target())
                                                        : std::string();
            std::optional<FileSlice> slice;  // plik i dzierżawa chunka żyją do końca wysyłki
            Response res = dispatch(req, context, slice);
            if (options.changed && req.method() != bhttp::verb::get && res.result_int() < 300) {
                options.changed();
            }
            res.version(11);
            res.keep_alive(keep_alive);
            const std::int64_t handled = common::diag::ms_since(started);
            const auto sending = common::diag::Clock::now();
            const auto trace = [&](std::uint64_t bytes, bool ok) {
                if (common::diag::on()) {
                    common::diag::line("http " + what + ": " + std::to_string(res.result_int()) +
                                       ", obsługa " + std::to_string(handled) + " ms, wysyłka " +
                                       common::diag::amount(bytes, common::diag::ms_since(sending)) +
                                       (ok ? "" : ", przerwana") + ", od " + context.peer_addr);
                }
            };
            if (slice) {
                const std::uint64_t length = slice->length;
                const bool ok = co_await write_slice(stream, res, *slice, options.idle_timeout);
                trace(length, ok);
                if (!ok || !keep_alive) {
                    break;
                }
                continue;
            }
            res.prepare_payload();
            beast::get_lowest_layer(stream).expires_after(options.idle_timeout);  // bez czasu obsługi
            auto [w_ec, w_n] = co_await bhttp::async_write(stream, res, kTuple);
            trace(res.body().size(), !w_ec);
            if (w_ec || !keep_alive) {
                break;
            }
        }
        beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
        co_await stream.async_shutdown(kTuple);
    }

    awaitable<void> run_events(TlsStream stream, Request req, Context context);

    awaitable<void> accept_loop(tcp::acceptor& acceptor, api::NetworkZone zone) {
        for (;;) {
            // Każde połączenie na własnym strandzie: kanał zdarzeń ma osobne korutyny czytania i zapisu.
            auto [ec, socket] = co_await acceptor.async_accept(asio::make_strand(ioc), kTuple);
            if (ec) {
                if (ec == asio::error::operation_aborted) {
                    co_return;
                }
                continue;
            }
            std::ignore =
                socket.set_option(tcp::no_delay(true), ec);  // 7-20: odpowiedź bez czekania na pakiet
            auto executor = socket.get_executor();
            asio::co_spawn(executor, session(std::move(socket), zone), asio::detached);
        }
    }

    awaitable<void> every(std::chrono::milliseconds period, void (EventHub::*step)()) {
        asio::steady_timer timer(co_await asio::this_coro::executor);
        for (;;) {
            timer.expires_after(period);
            auto [ec] = co_await timer.async_wait(kTuple);
            if (ec) {
                co_return;
            }
            (hub->*step)();
        }
    }
};

// ------------------------------------------------------------------------------------------ kanał zdarzeń
// Połączenie WebSocket (events.md): czytanie w korutynie sesji, zapis i terminy w osobnych korutynach na tym
// samym strandzie. Hub dokłada ramki przez `deliver` (post na strand), nigdy nie czeka na gniazdo.
class WsSession final : public EventSink, public std::enable_shared_from_this<WsSession> {
public:
    WsSession(TlsStream&& stream, TlsServer::Impl& server, Context context)
        : ws_(std::move(stream)),
          server_(&server),
          context_(std::move(context)),
          wake_(ws_.get_executor()),
          watchdog_(ws_.get_executor()) {
        queue_.start_with_hello();
    }

    WsSession(const WsSession&) = delete;
    WsSession& operator=(const WsSession&) = delete;
    WsSession(WsSession&&) = delete;
    WsSession& operator=(WsSession&&) = delete;
    ~WsSession() override { release(); }

    void deliver(QueuedFrame frame, std::int64_t current_rev) override {
        asio::post(ws_.get_executor(),
                   [self = shared_from_this(), f = std::move(frame), current_rev]() mutable {
                       if (self->closing_) {
                           return;
                       }
                       if (self->queue_.push(std::move(f), current_rev) == FrameQueue::Push::slow_consumer) {
                           self->begin_close(api::ws_close::slow_consumer, std::nullopt);
                           return;
                       }
                       self->wake_.cancel();
                   });
    }

    void close(std::uint16_t code, std::optional<QueuedFrame> last) override {
        asio::post(ws_.get_executor(), [self = shared_from_this(), code, l = std::move(last)]() mutable {
            self->begin_close(code, std::move(l));
        });
    }

    awaitable<void> run(Request req) {
        auto self = shared_from_this();
        const EventsOptions& opt = server_->options.events;
        // Muteks bazy nigdy nie jest trzymany przez `co_await` (korutyna może wrócić na innym wątku).
        std::optional<std::expected<EventsAdmission, Response>> admitted;
        {
            const std::lock_guard lock(server_->hub->db_mutex());
            admitted = server_->dispatcher->admit_events(req);
        }
        if (!*admitted) {
            co_await reject(std::move(admitted->error()));
            co_return;
        }
        EventsAdmission admission = std::move(**admitted);
        if (admission.principal) {
            if (!server_->hub->join(self, *admission.principal, admission.access_token, context_.zone)) {
                co_await reject(problem(api::ErrorCode::rate_limited));
                co_return;
            }
            joined_ = true;
            principal_ = std::move(admission.principal);
        } else {
            if (!server_->hub->enter_unauthenticated(context_.peer_addr)) {
                co_await reject(problem(api::ErrorCode::rate_limited));
                co_return;
            }
            unauthenticated_ = true;
            auth_deadline_ = SteadyClock::now() + opt.auth_timeout;
        }

        beast::get_lowest_layer(ws_).expires_never();
        websocket::stream_base::timeout timeouts{};
        timeouts.handshake_timeout = server_->options.handshake_timeout;
        timeouts.idle_timeout = websocket::stream_base::none();
        timeouts.keep_alive_pings = false;
        ws_.set_option(timeouts);
        ws_.set_option(websocket::permessage_deflate{});  // wyłączone (events.md §2 pkt 6)
        ws_.read_message_max(api::kMaxClientFrame);
        auto [accept_ec] = co_await ws_.async_accept(req, kTuple);
        if (accept_ec) {
            co_return;
        }
        ws_.text(true);
        asio::co_spawn(ws_.get_executor(), writer(self), asio::detached);
        asio::co_spawn(ws_.get_executor(), watchdog(self), asio::detached);
        if (principal_) {
            send_hello(*principal_);
            next_ping_ = SteadyClock::now() + opt.heartbeat;
        }
        co_await read_loop();
        finished_ = true;
        release();
        begin_close(api::ws_close::normal, std::nullopt);
        watchdog_.cancel();
    }

private:
    awaitable<void> reject(Response res) {
        res.version(11);
        res.prepare_payload();
        co_await bhttp::async_write(ws_.next_layer(), res, kTuple);
        beast::get_lowest_layer(ws_).expires_after(std::chrono::seconds(2));
        co_await ws_.next_layer().async_shutdown(kTuple);
    }

    void release() {
        if (joined_) {
            server_->hub->leave(this);
            joined_ = false;
        }
        if (unauthenticated_) {
            server_->hub->leave_unauthenticated(context_.peer_addr);
            unauthenticated_ = false;
        }
    }

    void enqueue(const api::EventData& data) {
        if (closing_) {
            return;
        }
        QueuedFrame f{api::type_of(data), std::make_shared<const std::string>(api::event_data(data))};
        if (queue_.push(std::move(f), 0) == FrameQueue::Push::slow_consumer) {
            begin_close(api::ws_close::slow_consumer, std::nullopt);
            return;
        }
        wake_.cancel();
    }

    void begin_close(std::uint16_t code, std::optional<QueuedFrame> last) {
        if (closing_) {
            return;
        }
        closing_ = true;
        close_code_ = code;
        queue_.clear();
        if (last) {
            queue_.push_unbounded(std::move(*last));
        }
        wake_.cancel();
    }

    void send_hello(const app::Principal& who) {
        api::HelloEvent h;
        h.server_id = server_->dispatcher->identity().server_id;
        h.server_rev = server_->hub->server_rev();
        h.device_id = who.device.id;
        h.user_id = who.user.id;
        h.role = who.user.role;
        h.zone = context_.zone;
        h.token_expires_at = who.token_expires_at;
        enqueue(h);
    }

    awaitable<void> read_loop() {
        const EventsOptions& opt = server_->options.events;
        beast::flat_buffer buffer;
        SteadyClock::time_point window = SteadyClock::now();
        std::size_t frames_in_window = 0;
        for (;;) {
            buffer.clear();
            auto [ec, n] = co_await ws_.async_read(buffer, kTuple);
            if (ec) {
                co_return;  // zamknięcie, błąd albo ramka > 4 KiB (Beast zamyka 1009)
            }
            if (closing_) {
                continue;  // czekamy na odpowiedź na ramkę zamknięcia
            }
            if (!ws_.got_text()) {
                begin_close(api::ws_close::unsupported_data, std::nullopt);
                continue;
            }
            const std::string text = beast::buffers_to_string(buffer.data());
            const auto frame = api::parse_event_frame(text, api::kMaxClientFrame);
            if (!frame) {
                begin_close(frame.error().code == api::ErrorCode::bad_request
                                ? api::ws_close::protocol_error
                                : api::ws_close::policy_violation,
                            std::nullopt);
                continue;
            }
            const bool is_auth = std::holds_alternative<api::AuthEvent>(frame->data);
            if (!is_auth) {
                const auto now = SteadyClock::now();
                if (now - window >= std::chrono::seconds(1)) {
                    window = now;
                    frames_in_window = 0;
                }
                if (++frames_in_window > opt.max_client_frames_per_second) {
                    begin_close(api::ws_close::policy_violation, std::nullopt);
                    continue;
                }
            }
            handle(frame->data);
        }
    }

    void handle(const api::EventData& data) {
        if (const auto* auth = std::get_if<api::AuthEvent>(&data)) {
            on_auth(auth->access_token);
            return;
        }
        if (!principal_) {
            begin_close(api::ws_close::policy_violation, std::nullopt);  // ramka przed `auth`
            return;
        }
        if (const auto* ping = std::get_if<api::PingEvent>(&data)) {
            enqueue(api::PongEvent{ping->t});
        } else if (const auto* pong = std::get_if<api::PongEvent>(&data)) {
            if (pong->t == last_ping_t_) {
                missed_pongs_ = 0;
            }
        } else {
            begin_close(api::ws_close::policy_violation, std::nullopt);  // typ nie od klienta
        }
    }

    void on_auth(const std::string& token) {
        app::AuthResult<app::Principal> who = std::unexpected(api::ErrorCode::internal);
        {
            const std::lock_guard lock(server_->hub->db_mutex());
            who = server_->dispatcher->authenticate(token);
        }
        if (!who) {
            begin_close(api::ws_close::unauthorized, std::nullopt);
            return;
        }
        if (principal_) {
            // Odnowienie tokenu: tylko to samo urządzenie (events.md §2 pkt 5).
            if (who->device.id != principal_->device.id) {
                begin_close(api::ws_close::policy_violation, std::nullopt);
                return;
            }
            server_->hub->renew(this, *who, token);
            send_hello(*who);
            principal_ = std::move(*who);
            return;
        }
        if (!server_->hub->join(shared_from_this(), *who, token, context_.zone)) {
            begin_close(api::ws_close::try_again_later, std::nullopt);
            return;
        }
        joined_ = true;
        if (unauthenticated_) {
            server_->hub->leave_unauthenticated(context_.peer_addr);
            unauthenticated_ = false;
        }
        send_hello(*who);
        principal_ = std::move(*who);
        next_ping_ = SteadyClock::now() + server_->options.events.heartbeat;
    }

    static awaitable<void> writer(std::shared_ptr<WsSession> self) {
        for (;;) {
            while (auto f = self->queue_.pop()) {
                const std::string text = api::wrap_event(f->type, ++self->seq_, *f->data);
                self->write_started_ = SteadyClock::now();
                auto [ec, n] = co_await self->ws_.async_write(asio::buffer(text), kTuple);
                self->write_started_.reset();
                if (ec) {
                    co_return;
                }
            }
            if (self->closing_) {
                if (!self->finished_) {
                    auto [ec] =
                        co_await self->ws_.async_close(websocket::close_reason(self->close_code_), kTuple);
                }
                co_return;
            }
            self->wake_.expires_at(SteadyClock::time_point::max());
            auto [ec] = co_await self->wake_.async_wait(kTuple);  // `cancel` = nowa praca
        }
    }

    static awaitable<void> watchdog(std::shared_ptr<WsSession> self) {
        const EventsOptions& opt = self->server_->options.events;
        for (;;) {
            self->watchdog_.expires_after(opt.watchdog);
            auto [ec] = co_await self->watchdog_.async_wait(kTuple);
            if (self->finished_) {
                co_return;
            }
            const auto now = SteadyClock::now();
            // Zapis stoi zbyt długo: gniazdo zamykane twardo (ramki zamknięcia i tak nie da się wysłać).
            if (self->write_started_ && now - *self->write_started_ > opt.write_stall) {
                boost::system::error_code ignored;
                [[maybe_unused]] const auto closed =
                    beast::get_lowest_layer(self->ws_).socket().close(ignored);
                co_return;
            }
            if (self->closing_) {
                continue;
            }
            if (!self->principal_) {
                if (now >= self->auth_deadline_) {
                    self->begin_close(api::ws_close::auth_timeout, std::nullopt);
                }
                continue;
            }
            if (now >= self->next_ping_) {
                if (self->missed_pongs_ >= 2) {
                    self->begin_close(api::ws_close::heartbeat_timeout, std::nullopt);
                    continue;
                }
                self->last_ping_t_ = wall_now();
                ++self->missed_pongs_;
                self->next_ping_ = now + opt.heartbeat;
                self->enqueue(api::PingEvent{self->last_ping_t_});
            }
        }
    }

    WsStream ws_;
    TlsServer::Impl* server_;
    Context context_;
    asio::steady_timer wake_;
    asio::steady_timer watchdog_;
    FrameQueue queue_;
    std::optional<app::Principal> principal_;
    std::int64_t seq_ = 0;
    bool closing_ = false;
    bool finished_ = false;
    bool joined_ = false;
    bool unauthenticated_ = false;
    std::uint16_t close_code_ = api::ws_close::normal;
    std::optional<SteadyClock::time_point> write_started_;
    SteadyClock::time_point auth_deadline_{};
    SteadyClock::time_point next_ping_{};
    app::UnixMs last_ping_t_ = -1;
    int missed_pongs_ = 0;
};

awaitable<void> TlsServer::Impl::run_events(TlsStream stream, Request req, Context context) {
    auto conn = std::make_shared<WsSession>(std::move(stream), *this, std::move(context));
    co_await conn->run(std::move(req));
}

TlsServer::TlsServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

TlsServer::~TlsServer() {
    stop();
}

std::vector<tcp::endpoint> TlsServer::bound() const {
    return impl_->endpoints;
}

std::expected<std::unique_ptr<TlsServer>, std::string> TlsServer::start(TlsServerOptions options,
                                                                        Dispatcher& dispatcher,
                                                                        EventHub& hub) {
    auto impl = std::make_unique<Impl>();
    impl->dispatcher = &dispatcher;
    impl->hub = &hub;
    impl->gate = std::make_unique<PublicGate>(options.public_limits);
    boost::system::error_code ec;
    // Tylko TLS 1.3 (ADR 0006).
    if (SSL_CTX_set_min_proto_version(impl->ctx.native_handle(), TLS1_3_VERSION) != 1) {
        return std::unexpected(std::string("nie da się wymusić TLS 1.3"));
    }
    // Wywołania z `ec` zwracają ten sam kod błędu: pierwszy błąd przerywa łańcuch.
    if (impl->ctx.set_options(ssl::context::no_compression, ec) ||
        impl->ctx.use_certificate_chain(asio::buffer(options.cert_pem), ec) ||
        impl->ctx.use_private_key(asio::buffer(options.key_pem), ssl::context::pem, ec)) {
        return std::unexpected("certyfikat albo klucz TLS: " + es::common::error_text(ec));
    }
    for (const Listener& l : options.listeners) {
        auto acceptor = std::make_unique<tcp::acceptor>(impl->ioc);
        if (acceptor->open(l.endpoint.protocol(), ec) ||
            acceptor->set_option(asio::socket_base::reuse_address(false), ec) ||
            acceptor->bind(l.endpoint, ec) ||
            acceptor->listen(asio::socket_base::max_listen_connections, ec)) {
            return std::unexpected("nasłuch " + l.endpoint.address().to_string() + ": " +
                                   es::common::error_text(ec));
        }
        impl->endpoints.push_back(acceptor->local_endpoint());
        impl->acceptors.push_back(std::move(acceptor));
    }
    impl->options = std::move(options);
    for (std::size_t i = 0; i < impl->acceptors.size(); ++i) {
        asio::co_spawn(impl->ioc, impl->accept_loop(*impl->acceptors[i], impl->options.listeners[i].zone),
                       asio::detached);
    }
    asio::co_spawn(impl->ioc, impl->every(impl->options.events.tick, &EventHub::tick), asio::detached);
    asio::co_spawn(impl->ioc, impl->every(impl->options.events.revalidate, &EventHub::revalidate),
                   asio::detached);
    if (impl->options.maintenance) {
        asio::co_spawn(impl->ioc, impl->maintenance_loop(), asio::detached);
    }
    for (unsigned i = 0; i < std::max(1U, impl->options.threads); ++i) {
        impl->threads.emplace_back([raw = impl.get()] { raw->ioc.run(); });
    }
    return std::unique_ptr<TlsServer>(new TlsServer(std::move(impl)));
}

void TlsServer::stop() noexcept {
    if (!impl_) {
        return;
    }
    impl_->ioc.stop();
    for (std::thread& t : impl_->threads) {
        if (t.joinable()) {
            t.join();
        }
    }
    impl_->threads.clear();
}

}  // namespace es::srv::http
