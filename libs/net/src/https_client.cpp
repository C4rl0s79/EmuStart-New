#include "es/net/https_client.hpp"

#include "ca_tls.hpp"
#include "pinned_tls.hpp"
#include "read_response.hpp"

#include "es/common/diag.hpp"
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
#include <tuple>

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
            if (workers.size() < kMaxWorkers && idle < queue.size()) {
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

NetResult<Response> HttpsClient::send(const Request& request, int max_rounds) {
    namespace diag = common::diag;
    const auto start = diag::Clock::now();
    auto res = send_rounds(request, max_rounds);
    if (diag::on()) {
        diag::line(
            "serwer " + std::string(http::to_string(request.method)) + ' ' + diag::address(request.target) +
            ": " +
            (res ? std::to_string(res->result_int()) + ", " +
                       diag::amount(res->body().size(), diag::ms_since(start))
                 : "błąd po " + std::to_string(diag::ms_since(start)) + " ms: " + res.error().message));
    }
    return res;
}

NetResult<Response> HttpsClient::send_rounds(const Request& request, int max_rounds) {
    if (endpoints_.empty()) {
        return fail(NetErrc::unreachable, "brak adresów serwera");
    }
    NetError last{NetErrc::unreachable, "brak odpowiedzi"};
    auto delay = options_.backoff;
    const int rounds = std::min(options_.rounds, max_rounds);
    std::optional<NetError> refused;  // pin albo TLS: nic nie wysłano, więc wolno spróbować innego adresu
    for (int round = 0; round < rounds; ++round) {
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
            if (!sent && (res.error().code == NetErrc::pin_mismatch || res.error().code == NetErrc::tls)) {
                if (!refused || refused->code != NetErrc::pin_mismatch) {
                    refused = std::move(res.error());
                }
                continue;
            }
            // Protokół i limit to nie problem sieci: inny adres tego samego serwera da to samo.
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
        if (refused) {
            return std::unexpected(std::move(*refused));
        }
        if (round + 1 < rounds) {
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

namespace {
// Serwer zerwał połączenie, np. przy ponownym uruchomieniu; to nie zła odpowiedź.
bool cut_off(const boost::system::error_code& ec) {
    return ec == http::error::end_of_stream || ec == asio::error::eof ||
           ec == asio::error::connection_reset || ec == asio::error::connection_aborted ||
           ec == asio::error::broken_pipe || ec == ssl::error::stream_truncated;
}
}  // namespace

NetResult<Response> HttpsClient::attempt(const Endpoint& endpoint, const Request& request, bool& sent) const {
    auto addrs = resolve(endpoint);
    if (!addrs) {
        return std::unexpected(std::move(addrs.error()));
    }
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    bool pin_failed = false;
    if (endpoint.ca) {
        detail::ca_context(ctx, options_.extra_ca_pem);
    } else {
        detail::pin_context(ctx, spki_sha256_, pin_failed);
    }
    const std::string& host_name = endpoint.ca ? endpoint.host : host_header_;

    beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);
    if (endpoint.ca) {
        if (!detail::expect_host(stream.native_handle(), host_name)) {
            return fail(NetErrc::tls, "TLS: nie można ustawić nazwy hosta do weryfikacji");
        }
    } else if (!is_ip(host_name)) {
        SSL_set_tlsext_host_name(stream.native_handle(), host_name.c_str());
    }
    http::request<http::string_body> req{request.method, request.target, 11};
    req.set(http::field::host, host_name);
    req.set(http::field::user_agent, std::string("EmuStart/") + std::string(common::kVersion));
    if (request.bearer) {
        req.set(http::field::authorization, "Bearer " + *request.bearer);
    }
    if (!request.range.empty()) {
        req.set(http::field::range, request.range);
    }
    if (!request.body.empty()) {
        req.set(http::field::content_type, request.content_type);
        req.body() = request.body;
    }
    req.prepare_payload();

    NetResult<Response> result = fail(NetErrc::unreachable, "nie rozpoczęto");
    asio::co_spawn(
        ioc,
        [&]() -> asio::awaitable<void> {
            // Przy kilku adresach nieosiągalny (np. domowy poza domem) nie może trzymać całego limitu.
            constexpr std::chrono::milliseconds kConnect{3000};
            beast::get_lowest_layer(stream).expires_after(
                endpoints_.size() > 1 ? std::min(options_.timeout, kConnect) : options_.timeout);
            auto [cec, ep] = co_await beast::get_lowest_layer(stream).async_connect(*addrs, kTuple);
            if (cec) {
                result = fail(cec == beast::error::timeout ? NetErrc::timeout : NetErrc::unreachable,
                              "połączenie z " + endpoint.host + ": " + es::common::error_text(cec));
                co_return;
            }
            boost::system::error_code
                nec;  // 7-20: bez tego każdy zapis czekał ok. 45 ms na potwierdzenie pakietu
            std::ignore =
                beast::get_lowest_layer(stream).socket().set_option(asio::ip::tcp::no_delay(true), nec);
            beast::get_lowest_layer(stream).expires_after(options_.timeout);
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
                result = fail(wec == beast::error::timeout ? NetErrc::timeout
                              : cut_off(wec)               ? NetErrc::unreachable
                                                           : NetErrc::protocol,
                              "wysyłanie: " + es::common::error_text(wec));
                co_return;
            }
            beast::flat_buffer buffer;
            http::response_parser<http::string_body> parser;
            parser.body_limit(options_.max_response_bytes);
            const auto rec2 = co_await detail::read_response(stream, buffer, parser, options_.timeout);
            if (rec2) {
                result = rec2 == http::error::body_limit ? fail(NetErrc::too_large, "odpowiedź za duża")
                         : rec2 == beast::error::timeout
                             ? fail(NetErrc::timeout, "odpowiedź: przekroczony czas")
                             : fail(!parser.is_header_done() && cut_off(rec2) ? NetErrc::unreachable
                                                                              : NetErrc::protocol,
                                    "odpowiedź: " + rec2.message());
                co_return;
            }
            result = parser.release();
            // Pośrednik działa, serwer nie (502, 504, 52x/530 Cloudflare): dla klienta to brak serwera.
            if (const unsigned st = result->result_int();
                endpoint.ca && (st == 502 || st == 504 || (st >= 520 && st <= 530))) {
                sent = st == 504 || st == 520 || st == 524;  // żądanie mogło już dojść do serwera
                result = fail(NetErrc::unreachable,
                              "serwer za tunelem nie odpowiada (" + std::to_string(st) + ")");
            }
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
