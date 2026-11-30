#include "es/srv/http/tls_server.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/error.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <openssl/ssl.h>

#include <map>
#include <mutex>
#include <thread>

namespace es::srv::http {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace ssl = asio::ssl;
using asio::awaitable;
using asio::ip::tcp;
constexpr auto kTuple = asio::as_tuple(asio::use_awaitable);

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

}  // namespace

// Liczniki strefy publicznej (ADR 0007): połączenia łącznie i na adres, żądania na sekundę na adres.
class PublicGate {
public:
    explicit PublicGate(PublicLimits limits) : limits_(limits) {}

    bool enter(const std::string& addr) {
        const std::lock_guard lock(mu_);
        if (total_ >= limits_.max_connections || per_addr_[addr] >= limits_.max_per_address) {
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
        }
    }
    bool allow_request(const std::string& addr) {
        const std::lock_guard lock(mu_);
        const auto second = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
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
    std::mutex dispatch_mu;  // jedno połączenie SQLite: żądania obsługiwane po kolei
    asio::io_context ioc;
    ssl::context ctx{ssl::context::tls_server};
    std::vector<std::unique_ptr<tcp::acceptor>> acceptors;
    std::vector<tcp::endpoint> endpoints;
    std::vector<std::thread> threads;
    std::unique_ptr<PublicGate> gate;

    Response dispatch(const Request& req, const Context& ctx_) {
        const std::lock_guard lock(dispatch_mu);
        try {
            return dispatcher->handle(req, ctx_);
        } catch (const std::exception&) {
            return problem(api::ErrorCode::internal);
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
        const std::string addr = peer.to_string();
        const bool is_public = zone == api::NetworkZone::public_;
        if (is_public && !gate->enter(addr)) {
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
        const Context context{zone, addr};
        for (;;) {
            bhttp::request_parser<bhttp::string_body> parser;
            parser.header_limit(static_cast<std::uint32_t>(options.max_header_bytes));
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
            if (is_public && !gate->allow_request(addr)) {
                Response res = problem(api::ErrorCode::rate_limited);
                co_await bhttp::async_write(stream, res, kTuple);
                break;
            }
            // Limit treści z tabeli tras, sprawdzany przed odczytem treści (413 bez czytania).
            bool known = true;
            api::HttpMethod method = api::HttpMethod::get;
            switch (parser.get().method()) {
                case bhttp::verb::get:
                    method = api::HttpMethod::get;
                    break;
                case bhttp::verb::post:
                    method = api::HttpMethod::post;
                    break;
                case bhttp::verb::put:
                    method = api::HttpMethod::put;
                    break;
                case bhttp::verb::delete_:
                    method = api::HttpMethod::delete_;
                    break;
                default:
                    known = false;
            }
            std::string_view target = parser.get().target();
            target = target.substr(0, target.find('?'));
            const auto route = known ? match_route(method, target) : std::nullopt;
            const std::uint64_t limit = route ? api::route(route->id).max_body : 0;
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
            const bool keep_alive = req.keep_alive();
            Response res = dispatch(req, context);
            res.version(11);
            res.keep_alive(keep_alive);
            res.prepare_payload();
            auto [w_ec, w_n] = co_await bhttp::async_write(stream, res, kTuple);
            if (w_ec || !keep_alive) {
                break;
            }
        }
        beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
        co_await stream.async_shutdown(kTuple);
    }

    awaitable<void> accept_loop(tcp::acceptor& acceptor, api::NetworkZone zone) {
        for (;;) {
            auto [ec, socket] = co_await acceptor.async_accept(kTuple);
            if (ec) {
                if (ec == asio::error::operation_aborted) {
                    co_return;
                }
                continue;
            }
            asio::co_spawn(acceptor.get_executor(), session(std::move(socket), zone), asio::detached);
        }
    }
};

TlsServer::TlsServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

TlsServer::~TlsServer() {
    stop();
}

std::vector<tcp::endpoint> TlsServer::bound() const {
    return impl_->endpoints;
}

std::expected<std::unique_ptr<TlsServer>, std::string> TlsServer::start(TlsServerOptions options,
                                                                        Dispatcher& dispatcher) {
    auto impl = std::make_unique<Impl>();
    impl->dispatcher = &dispatcher;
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
        return std::unexpected("certyfikat albo klucz TLS: " + ec.message());
    }
    for (const Listener& l : options.listeners) {
        auto acceptor = std::make_unique<tcp::acceptor>(impl->ioc);
        if (acceptor->open(l.endpoint.protocol(), ec) ||
            acceptor->set_option(asio::socket_base::reuse_address(false), ec) ||
            acceptor->bind(l.endpoint, ec) ||
            acceptor->listen(asio::socket_base::max_listen_connections, ec)) {
            return std::unexpected("nasłuch " + l.endpoint.address().to_string() + ": " + ec.message());
        }
        impl->endpoints.push_back(acceptor->local_endpoint());
        impl->acceptors.push_back(std::move(acceptor));
    }
    impl->options = std::move(options);
    for (std::size_t i = 0; i < impl->acceptors.size(); ++i) {
        asio::co_spawn(impl->ioc, impl->accept_loop(*impl->acceptors[i], impl->options.listeners[i].zone),
                       asio::detached);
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
