#include "es/net/events_client.hpp"

#include "ca_tls.hpp"
#include "pinned_tls.hpp"

#include "es/common/error_text.hpp"
#include "es/common/version.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <exception>
#include <tuple>

namespace es::net {

namespace {

namespace asio = boost::asio;
namespace ssl = asio::ssl;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;
using Ws = websocket::stream<beast::ssl_stream<beast::tcp_stream>>;

constexpr auto kTuple = asio::as_tuple(asio::use_awaitable);

std::unexpected<NetError> fail(NetErrc code, std::string message) {
    return std::unexpected(NetError{code, std::move(message)});
}

void rethrow(const std::exception_ptr& e) {
    if (e) {
        std::rethrow_exception(e);
    }
}

}  // namespace

struct EventsClient::Impl {
    std::vector<Endpoint> endpoints;
    std::string spki;
    std::string host;
    EventsOptions options;
    asio::io_context ioc;
    ssl::context ctx{ssl::context::tls_client};
    ssl::context ca_ctx{ssl::context::tls_client};  // adresy `ca` (tunel)
    bool pin_failed = false;
    std::unique_ptr<Ws> ws;
    std::optional<std::uint16_t> close_code;
    // Odczyt trwa między wywołaniami `read`: limit czasu na `tcp_stream` zamknąłby gniazdo WebSocket.
    beast::flat_buffer buf;
    bool reading = false;
    std::optional<NetResult<std::string>> ready;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        if (ws && reading) {  // oczekujący odczyt kończy się błędem, zanim zniknie strumień
            boost::system::error_code ec;
            [[maybe_unused]] const auto closed = beast::get_lowest_layer(*ws).socket().close(ec);
            ioc.restart();
            ioc.poll();
        }
    }

    void start_read() {
        reading = true;
        ws->async_read(buf, [this](boost::system::error_code ec, std::size_t /*n*/) {
            reading = false;
            if (ec) {
                if (ec == websocket::error::closed) {
                    close_code = static_cast<std::uint16_t>(ws->reason().code);
                }
                ready = fail(ec == websocket::error::buffer_overflow ? NetErrc::too_large : NetErrc::protocol,
                             "kanał zdarzeń: " + es::common::error_text(ec));
                return;
            }
            ready = beast::buffers_to_string(buf.data());
            buf.consume(buf.size());
        });
    }

    // Jedna operacja asynchroniczna do końca (klient jest synchroniczny dla wywołującego).
    template <class Op>
    void run(Op op) {
        ioc.restart();
        asio::co_spawn(ioc, std::move(op), rethrow);
        ioc.run();
    }
};

EventsClient::EventsClient(std::vector<Endpoint> endpoints, std::string spki_sha256, std::string host_header,
                           EventsOptions options)
    : impl_(std::make_unique<Impl>()) {
    impl_->endpoints = std::move(endpoints);
    impl_->spki = std::move(spki_sha256);
    impl_->host = std::move(host_header);
    impl_->options = options;
    detail::pin_context(impl_->ctx, impl_->spki, impl_->pin_failed);
    detail::ca_context(impl_->ca_ctx, {});
}

EventsClient::EventsClient(EventsClient&&) noexcept = default;
EventsClient& EventsClient::operator=(EventsClient&&) noexcept = default;
EventsClient::~EventsClient() = default;

NetResult<void> EventsClient::connect(const std::string& access_token) {
    Impl& s = *impl_;
    NetResult<void> result = fail(NetErrc::unreachable, "brak adresów serwera");
    std::optional<NetError> mismatch;
    for (const Endpoint& ep : s.endpoints) {
        s.pin_failed = false;
        s.ws = std::make_unique<Ws>(s.ioc, ep.ca ? s.ca_ctx : s.ctx);
        if (ep.ca && !detail::expect_host(s.ws->next_layer().native_handle(), ep.host)) {
            result = fail(NetErrc::tls, "TLS: nie można ustawić nazwy hosta do weryfikacji");
            continue;
        }
        s.run([&]() -> asio::awaitable<void> {
            tcp::resolver resolver(s.ioc);
            auto [rec, results] = co_await resolver.async_resolve(ep.host, std::to_string(ep.port), kTuple);
            if (rec) {
                result = fail(NetErrc::unreachable, "nie można ustalić adresu " + ep.host);
                co_return;
            }
            // Jak w `HttpsClient`: martwy adres nie wstrzymuje następnego na cały limit.
            constexpr std::chrono::milliseconds kConnect{3'000};
            beast::get_lowest_layer(*s.ws).expires_after(s.endpoints.size() > 1
                                                             ? std::min(s.options.connect_timeout, kConnect)
                                                             : s.options.connect_timeout);
            auto [cec, conn] = co_await beast::get_lowest_layer(*s.ws).async_connect(results, kTuple);
            if (cec) {
                result = fail(NetErrc::unreachable,
                              "połączenie z " + ep.host + ": " + es::common::error_text(cec));
                co_return;
            }
            beast::get_lowest_layer(*s.ws).expires_after(s.options.connect_timeout);
            auto [hec] = co_await s.ws->next_layer().async_handshake(ssl::stream_base::client, kTuple);
            if (hec) {
                result = s.pin_failed
                             ? fail(NetErrc::pin_mismatch, "klucz serwera nie zgadza się z przypiętym")
                             : fail(NetErrc::tls, "TLS: " + es::common::error_text(hec));
                co_return;
            }
            s.ws->set_option(websocket::stream_base::decorator([&access_token](websocket::request_type& r) {
                r.set(beast::http::field::authorization, "Bearer " + access_token);
                r.set(beast::http::field::user_agent,
                      std::string("EmuStart/") + std::string(common::kVersion));
            }));
            s.ws->read_message_max(s.options.max_frame_bytes);
            auto [wec] = co_await s.ws->async_handshake(ep.ca ? ep.host : s.host, "/api/v1/events", kTuple);
            if (wec) {
                result = fail(NetErrc::protocol, "upgrade kanału zdarzeń: " + es::common::error_text(wec));
                co_return;
            }
            // Od teraz czasy pilnuje WebSocket (serwer wysyła `ping` co 30 s), nie `tcp_stream`.
            beast::get_lowest_layer(*s.ws).expires_never();
            s.ws->set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
            result = {};
        });
        if (result) {
            return result;
        }
        if (result.error().code == NetErrc::pin_mismatch) {
            mismatch = result.error();  // nic nie wysłano: inny adres może być właściwym serwerem
        }
    }
    return mismatch ? std::unexpected(std::move(*mismatch)) : std::move(result);
}

NetResult<std::optional<std::string>> EventsClient::read(std::chrono::milliseconds timeout) {
    Impl& s = *impl_;
    if (!s.ws) {
        return fail(NetErrc::protocol, "brak połączenia");
    }
    if (!s.ready && !s.reading) {
        s.start_read();
    }
    if (!s.ready) {
        s.ioc.restart();
        s.ioc.run_for(timeout);
    }
    if (!s.ready) {
        return std::optional<std::string>{};
    }
    auto frame = std::move(*s.ready);
    s.ready.reset();
    if (!frame) {
        return std::unexpected(std::move(frame.error()));
    }
    return std::optional<std::string>(std::move(*frame));
}

NetResult<void> EventsClient::send(const std::string& text) {
    Impl& s = *impl_;
    if (!s.ws) {
        return fail(NetErrc::protocol, "brak połączenia");
    }
    bool done = false;
    boost::system::error_code ec;
    s.ws->text(true);
    s.ws->async_write(asio::buffer(text), [&](boost::system::error_code e, std::size_t /*n*/) {
        done = true;
        ec = e;
    });
    // Zapis może iść równolegle z oczekującym odczytem; ten, jeśli skończy się po drodze, czeka w `ready`.
    s.ioc.restart();
    const auto deadline = std::chrono::steady_clock::now() + s.options.connect_timeout;
    while (!done && std::chrono::steady_clock::now() < deadline) {
        s.ioc.run_one_until(deadline);
    }
    if (!done) {
        // Zapis wskazuje na `text`, `done` i `ec`: musi się skończyć, zanim ta funkcja wróci.
        boost::system::error_code ignored;
        std::ignore = beast::get_lowest_layer(*s.ws).socket().close(ignored);
        while (!done && s.ioc.run_one() > 0) {
        }
        return fail(NetErrc::timeout, "kanał zdarzeń: zapis nie zakończył się w czasie");
    }
    if (ec) {
        return fail(NetErrc::protocol, "kanał zdarzeń: " + es::common::error_text(ec));
    }
    return {};
}

std::optional<std::uint16_t> EventsClient::close_code() const noexcept {
    return impl_->close_code;
}

}  // namespace es::net
