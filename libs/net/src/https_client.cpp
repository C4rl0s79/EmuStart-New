#include "es/net/https_client.hpp"

#include "pinned_tls.hpp"

#include "es/common/error_text.hpp"
#include "es/common/version.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <condition_variable>
#include <deque>
#include <exception>
#include <future>
#include <mutex>
#include <thread>

namespace es::net {

namespace {

namespace asio = boost::asio;
namespace ssl = asio::ssl;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;

constexpr auto kTuple = asio::as_tuple(asio::use_awaitable);

std::unexpected<NetError> fail(NetErrc code, std::string message) {
    return std::unexpected(NetError{code, std::move(message)});
}

bool is_ip(const std::string& host) {
    boost::system::error_code ec;
    (void)asio::ip::make_address(host, ec);
    return !ec;
}

bool idempotent(http::verb v) {
    return v == http::verb::get || v == http::verb::head || v == http::verb::put;
}

std::vector<tcp::endpoint> system_resolve(const std::string& host, std::uint16_t port) {
    asio::io_context ioc;
    tcp::resolver resolver(ioc);
    boost::system::error_code ec;
    const auto results = resolver.resolve(host, std::to_string(port), ec);
    std::vector<tcp::endpoint> out;
    if (!ec) {
        for (const auto& r : results) {
            out.push_back(r.endpoint());
        }
    }
    return out;
}

}  // namespace

struct HttpsClient::DnsPool {
    static constexpr std::size_t kMaxWorkers = 4;
    static constexpr std::size_t kMaxQueued = 16;

    struct Task {
        std::string host;
        std::uint16_t port = 0;
        std::function<std::vector<tcp::endpoint>(const std::string&, std::uint16_t)> fn;
        std::shared_ptr<std::promise<std::vector<tcp::endpoint>>> done;
    };

    ~DnsPool() {
        {
            const std::lock_guard lock(mu);
            stopping = true;
        }
        cv.notify_all();
        for (std::thread& t : workers) {
            if (t.joinable()) {
                t.join();
            }
        }
    }

    std::optional<std::future<std::vector<tcp::endpoint>>> submit(
        std::string host, std::uint16_t port,
        std::function<std::vector<tcp::endpoint>(const std::string&, std::uint16_t)> fn) {
        auto done = std::make_shared<std::promise<std::vector<tcp::endpoint>>>();
        auto fut = done->get_future();
        {
            const std::lock_guard lock(mu);
            if (stopping || queue.size() >= kMaxQueued) {
                return std::nullopt;
            }
            queue.push_back(Task{std::move(host), port, std::move(fn), std::move(done)});
            if (workers.size() < kMaxWorkers && idle == 0) {
                workers.emplace_back([this] { run(); });
            }
        }
        cv.notify_one();
        return fut;
    }

    void run() {
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mu);
                ++idle;
                cv.wait(lock, [this] { return stopping || !queue.empty(); });
                --idle;
                if (stopping && queue.empty()) {
                    return;
                }
                task = std::move(queue.front());
                queue.pop_front();
            }
            try {
                task.done->set_value(task.fn(task.host, task.port));
            } catch (...) {
                task.done->set_exception(std::current_exception());
            }
        }
    }

    std::mutex mu;
    std::condition_variable cv;
    std::deque<Task> queue;
    std::vector<std::thread> workers;
    std::size_t idle = 0;
    bool stopping = false;
};

HttpsClient::HttpsClient(std::vector<Endpoint> endpoints, std::string spki_sha256, std::string host_header,
                         HttpsOptions options)
    : endpoints_(std::move(endpoints)),
      spki_sha256_(std::move(spki_sha256)),
      host_header_(std::move(host_header)),
      options_(std::move(options)),
      dns_(std::make_shared<DnsPool>()) {}

NetResult<Response> HttpsClient::send(const Request& request) {
    if (endpoints_.empty()) {
        return fail(NetErrc::unreachable, "brak adresów serwera");
    }
    NetError last{NetErrc::unreachable, "brak odpowiedzi"};
    auto delay = options_.backoff;
    for (int round = 0; round < options_.rounds; ++round) {
        for (std::size_t k = 0; k < endpoints_.size(); ++k) {
            const std::size_t idx = (preferred_->load() + k) % endpoints_.size();
            bool sent = false;
            NetResult<Response> res = fail(NetErrc::protocol, "nie rozpoczęto");
            try {
                res = attempt(endpoints_[idx], request, sent);
            } catch (const std::exception& e) {
                return fail(NetErrc::protocol, std::string("błąd wewnętrzny połączenia: ") + e.what());
            } catch (...) {
                return fail(NetErrc::protocol, "błąd wewnętrzny połączenia");
            }
            if (res) {
                preferred_->store(idx);
                return res;
            }
            // Pin, TLS i protokół to nie problem sieci: inny adres tego samego serwera da to samo.
            if (res.error().code != NetErrc::unreachable && res.error().code != NetErrc::timeout) {
                return std::unexpected(std::move(res.error()));
            }
            if (sent && !idempotent(request.method)) {
                res.error().message =
                    "serwer mógł przyjąć żądanie, sprawdź stan (" + res.error().message + ")";
                return std::unexpected(std::move(res.error()));
            }
            last = std::move(res.error());
        }
        if (round + 1 < options_.rounds) {
            if (options_.sleep) {
                options_.sleep(delay);
            } else {
                std::this_thread::sleep_for(delay);
            }
            delay *= 2;
        }
    }
    return std::unexpected(std::move(last));
}

NetResult<std::vector<tcp::endpoint>> HttpsClient::resolve(const Endpoint& endpoint) const {
    auto fn = options_.resolve ? options_.resolve : system_resolve;
    std::vector<tcp::endpoint> addrs;
    if (!options_.resolve && is_ip(endpoint.host)) {
        addrs = fn(endpoint.host, endpoint.port);  // bez DNS
    } else {
        // AUD-05: ograniczona pula wątków DNS z właścicielem (bez detach()).
        auto ready = dns_->submit(endpoint.host, endpoint.port, fn);
        if (!ready || ready->wait_for(options_.timeout) != std::future_status::ready) {
            return fail(NetErrc::timeout, "ustalanie adresu " + endpoint.host + ": przekroczony czas");
        }
        addrs = ready->get();  // wyjątek atrapy/DNS → `send`
    }
    if (addrs.empty()) {
        return fail(NetErrc::unreachable, "nie można ustalić adresu " + endpoint.host);
    }
    return addrs;
}

NetResult<Response> HttpsClient::attempt(const Endpoint& endpoint, const Request& request, bool& sent) const {
    auto addrs = resolve(endpoint);
    if (!addrs) {
        return std::unexpected(std::move(addrs.error()));
    }
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    bool pin_failed = false;
    detail::pin_context(ctx, spki_sha256_, pin_failed);

    beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);
    if (!is_ip(host_header_)) {
        SSL_set_tlsext_host_name(stream.native_handle(), host_header_.c_str());
    }
    http::request<http::string_body> req{request.method, request.target, 11};
    req.set(http::field::host, host_header_);
    req.set(http::field::user_agent, std::string("EmuStart/") + std::string(common::kVersion));
    if (request.bearer) {
        req.set(http::field::authorization, "Bearer " + *request.bearer);
    }
    if (!request.body.empty()) {
        req.set(http::field::content_type, "application/json");
        req.body() = request.body;
    }
    req.prepare_payload();

    NetResult<Response> result = fail(NetErrc::unreachable, "nie rozpoczęto");
    asio::co_spawn(
        ioc,
        [&]() -> asio::awaitable<void> {
            beast::get_lowest_layer(stream).expires_after(options_.timeout);
            auto [cec, ep] = co_await beast::get_lowest_layer(stream).async_connect(*addrs, kTuple);
            if (cec) {
                result = fail(cec == beast::error::timeout ? NetErrc::timeout : NetErrc::unreachable,
                              "połączenie z " + endpoint.host + ": " + es::common::error_text(cec));
                co_return;
            }
            auto [hec] = co_await stream.async_handshake(ssl::stream_base::client, kTuple);
            if (hec) {
                result = pin_failed ? fail(NetErrc::pin_mismatch, "klucz serwera nie zgadza się z przypiętym")
                         : hec == beast::error::timeout
                             ? fail(NetErrc::timeout, "TLS: przekroczony czas")
                             : fail(NetErrc::tls, "TLS: " + es::common::error_text(hec));
                co_return;
            }
            sent = true;
            auto [wec, wn] = co_await http::async_write(stream, req, kTuple);
            if (wec) {
                result = fail(wec == beast::error::timeout ? NetErrc::timeout : NetErrc::protocol,
                              "wysyłanie: " + es::common::error_text(wec));
                co_return;
            }
            beast::flat_buffer buffer;
            http::response_parser<http::string_body> parser;
            parser.body_limit(options_.max_response_bytes);
            auto [rec2, rn] = co_await http::async_read(stream, buffer, parser, kTuple);
            if (rec2) {
                result = rec2 == http::error::body_limit ? fail(NetErrc::too_large, "odpowiedź za duża")
                         : rec2 == beast::error::timeout
                             ? fail(NetErrc::timeout, "odpowiedź: przekroczony czas")
                             : fail(NetErrc::protocol, "odpowiedź: " + rec2.message());
                co_return;
            }
            result = parser.release();
            beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
            auto [sec] = co_await stream.async_shutdown(kTuple);
            (void)sec;  // serwer może zamknąć połączenie pierwszy
        },
        [](const std::exception_ptr& e) {
            if (e) {
                std::rethrow_exception(e);
            }
        });
    ioc.run();
    return result;
}

NetResult<std::string> probe_server_spki(const Endpoint& endpoint, std::chrono::milliseconds timeout) {
    if (endpoint.host.empty() || endpoint.port == 0) {
        return fail(NetErrc::unreachable, "pusty adres serwera");
    }
    asio::io_context ioc{1};
    ssl::context ctx(ssl::context::tls_client);
    SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_3_VERSION);
    ctx.set_verify_mode(ssl::verify_peer);
    std::string observed_pin;
    ctx.set_verify_callback([&observed_pin](bool /*preverified*/, ssl::verify_context& vc) {
        X509_STORE_CTX* store = vc.native_handle();
        if (X509_STORE_CTX_get_error_depth(store) != 0) {
            return true;
        }
        X509* cert = X509_STORE_CTX_get_current_cert(store);
        unsigned char* der = nullptr;
        const int n = cert != nullptr ? i2d_X509(cert, &der) : 0;
        if (n > 0) {
            if (auto pin = crypto::spki_sha256_hex(
                    std::span<const std::uint8_t>(der, static_cast<std::size_t>(n)))) {
                observed_pin = std::move(*pin);
            }
            OPENSSL_free(der);
        }
        return !observed_pin.empty();
    });

    beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);
    if (!is_ip(endpoint.host)) {
        SSL_set_tlsext_host_name(stream.native_handle(), endpoint.host.c_str());
    }
    NetResult<std::string> result = fail(NetErrc::unreachable, "brak odpowiedzi serwera");
    asio::co_spawn(
        ioc,
        [&]() -> asio::awaitable<void> {
            tcp::resolver resolver(ioc);
            auto [rec, addrs] =
                co_await resolver.async_resolve(endpoint.host, std::to_string(endpoint.port), kTuple);
            if (rec || addrs.empty()) {
                result = fail(NetErrc::unreachable, "nie można rozwiązać adresu: " + endpoint.host);
                co_return;
            }
            beast::get_lowest_layer(stream).expires_after(timeout);
            auto [cec, ep] = co_await beast::get_lowest_layer(stream).async_connect(addrs, kTuple);
            (void)ep;
            if (cec) {
                result = fail(cec == beast::error::timeout ? NetErrc::timeout : NetErrc::unreachable,
                              "połączenie: " + cec.message());
                co_return;
            }
            auto [hec] = co_await stream.async_handshake(ssl::stream_base::client, kTuple);
            if (hec) {
                result = fail(hec == beast::error::timeout ? NetErrc::timeout : NetErrc::tls,
                              "TLS: " + hec.message());
                co_return;
            }
            if (observed_pin.empty()) {
                result = fail(NetErrc::tls, "serwer nie przedstawił certyfikatu");
                co_return;
            }
            result = observed_pin;
            beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
            auto [sec] = co_await stream.async_shutdown(kTuple);
            (void)sec;
        },
        [](const std::exception_ptr& e) {
            if (e) {
                std::rethrow_exception(e);
            }
        });
    ioc.run();
    return result;
}

}  // namespace es::net
