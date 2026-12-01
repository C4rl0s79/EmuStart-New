#include "es/net/https_client.hpp"

#include "es/common/version.hpp"
#include "es/crypto/ct.hpp"
#include "es/crypto/spki.hpp"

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

#include <exception>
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

}  // namespace

HttpsClient::HttpsClient(std::vector<Endpoint> endpoints, std::string spki_sha256, std::string host_header,
                         HttpsOptions options)
    : endpoints_(std::move(endpoints)),
      spki_sha256_(std::move(spki_sha256)),
      host_header_(std::move(host_header)),
      options_(std::move(options)) {}

NetResult<Response> HttpsClient::send(const Request& request) {
    if (endpoints_.empty()) {
        return fail(NetErrc::unreachable, "brak adresów serwera");
    }
    NetError last{NetErrc::unreachable, "brak odpowiedzi"};
    auto delay = options_.backoff;
    for (int round = 0; round < options_.rounds; ++round) {
        for (std::size_t k = 0; k < endpoints_.size(); ++k) {
            const std::size_t idx = (preferred_ + k) % endpoints_.size();
            auto res = attempt(endpoints_[idx], request);
            if (res) {
                preferred_ = idx;
                return res;
            }
            // Pin, TLS i protokół to nie problem sieci: inny adres tego samego serwera da to samo.
            if (res.error().code != NetErrc::unreachable && res.error().code != NetErrc::timeout) {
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

NetResult<Response> HttpsClient::attempt(const Endpoint& endpoint, const Request& request) const {
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_3_VERSION);
    ctx.set_verify_mode(ssl::verify_peer);
    bool pin_failed = false;
    // Zamiast łańcucha CA: certyfikat serwera (głębokość 0) musi mieć przypięty klucz publiczny.
    ctx.set_verify_callback([this, &pin_failed](bool /*preverified*/, ssl::verify_context& vc) {
        X509_STORE_CTX* store = vc.native_handle();
        if (X509_STORE_CTX_get_error_depth(store) != 0) {
            return true;
        }
        X509* cert = X509_STORE_CTX_get_current_cert(store);
        unsigned char* der = nullptr;
        const int n = cert != nullptr ? i2d_X509(cert, &der) : 0;
        std::optional<std::string> pin;
        if (n > 0) {
            pin = crypto::spki_sha256_hex(std::span<const std::uint8_t>(der, static_cast<std::size_t>(n)));
            OPENSSL_free(der);
        }
        const bool ok = pin && crypto::ct_equal(*pin, spki_sha256_);
        pin_failed = pin_failed || !ok;
        return ok;
    });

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
            tcp::resolver resolver(ioc);
            auto [rec, results] =
                co_await resolver.async_resolve(endpoint.host, std::to_string(endpoint.port), kTuple);
            if (rec) {
                result = fail(NetErrc::unreachable, "nie można ustalić adresu " + endpoint.host);
                co_return;
            }
            beast::get_lowest_layer(stream).expires_after(options_.timeout);
            auto [cec, ep] = co_await beast::get_lowest_layer(stream).async_connect(results, kTuple);
            if (cec) {
                result = fail(cec == beast::error::timeout ? NetErrc::timeout : NetErrc::unreachable,
                              "połączenie z " + endpoint.host + ": " + cec.message());
                co_return;
            }
            auto [hec] = co_await stream.async_handshake(ssl::stream_base::client, kTuple);
            if (hec) {
                result = pin_failed ? fail(NetErrc::pin_mismatch, "klucz serwera nie zgadza się z przypiętym")
                         : hec == beast::error::timeout ? fail(NetErrc::timeout, "TLS: przekroczony czas")
                                                        : fail(NetErrc::tls, "TLS: " + hec.message());
                co_return;
            }
            auto [wec, wn] = co_await http::async_write(stream, req, kTuple);
            if (wec) {
                result = fail(wec == beast::error::timeout ? NetErrc::timeout : NetErrc::protocol,
                              "wysyłanie: " + wec.message());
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

}  // namespace es::net
