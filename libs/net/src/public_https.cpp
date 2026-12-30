#include "es/net/public_https.hpp"

#include "ca_tls.hpp"
#include "read_response.hpp"

#include "es/common/diag.hpp"
#include "es/common/error_text.hpp"
#include "es/common/version.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/file_base.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/http/file_body.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#ifdef _WIN32
#include <windows.h>
// Po windows.h: wincrypt korzysta z jego typów.
#include <wincrypt.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <condition_variable>
#include <exception>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

namespace es::net {

namespace {

namespace asio = boost::asio;
namespace ssl = asio::ssl;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using Clock = std::chrono::steady_clock;

constexpr auto kTuple = asio::as_tuple(asio::use_awaitable);

std::unexpected<NetError> fail(NetErrc code, std::string message) {
    return std::unexpected(NetError{code, std::move(message)});
}

struct Url {
    std::string host;  // małe litery, tylko nazwa (bez adresu IP)
    std::uint16_t port = 443;
    std::string target;  // ścieżka i zapytanie, bez fragmentu
};

bool has_control(std::string_view s) {
    return std::ranges::any_of(s, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u <= 0x20U || u == 0x7FU;
    });
}

// Porównanie ASCII bez wielkości liter (schemat, nazwy nagłówków; nie sekrety).
bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

NetResult<Url> parse_url(std::string_view url) {
    constexpr std::string_view kScheme = "https://";
    if (!iequals(url.substr(0, kScheme.size()), kScheme)) {
        return fail(NetErrc::blocked, "dozwolony tylko schemat https");
    }
    url.remove_prefix(kScheme.size());
    const std::size_t end = url.find_first_of("/?#");
    const std::string_view authority = url.substr(0, end);
    std::string_view rest = end == std::string_view::npos ? std::string_view{} : url.substr(end);
    if (authority.find('@') != std::string_view::npos) {
        return fail(NetErrc::blocked, "dane logowania w adresie");
    }
    Url u;
    const std::size_t colon = authority.rfind(':');
    const std::string_view host = authority.substr(0, colon);
    if (colon != std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1);
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(port.data(), port.data() + port.size(), value);
        if (ec != std::errc{} || ptr != port.data() + port.size() || value == 0 || value > 65535U) {
            return fail(NetErrc::blocked, "zły port w adresie");
        }
        u.port = static_cast<std::uint16_t>(value);
    }
    if (host.empty() || host.size() > 253 || host.front() == '.' || host.back() == '.') {
        return fail(NetErrc::blocked, "zła nazwa hosta");
    }
    for (const char c : host) {
        const auto l = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (!((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9') || l == '.' || l == '-')) {
            return fail(NetErrc::blocked, "niedozwolony znak w nazwie hosta");
        }
        u.host.push_back(l);
    }
    boost::system::error_code ip_ec;
    (void)asio::ip::make_address(u.host, ip_ec);
    if (!ip_ec) {
        return fail(NetErrc::blocked, "adres IP zamiast nazwy hosta");
    }
    rest = rest.substr(0, rest.find('#'));
    if (has_control(rest)) {
        return fail(NetErrc::blocked, "znaki sterujące w adresie");
    }
    u.target = rest.empty() || rest.front() != '/' ? "/" + std::string(rest) : std::string(rest);
    return u;
}

bool host_allowed(const std::string& host, const std::vector<std::string>& allowed) {
    return std::ranges::any_of(allowed, [&](const std::string& pattern) {
        if (pattern.starts_with("*.")) {
            const std::string_view suffix = std::string_view(pattern).substr(1);  // ".domena"
            return host.size() > suffix.size() && host.ends_with(suffix);
        }
        return host == pattern;
    });
}

bool v4_public(const asio::ip::address_v4& a) {
    struct Range {
        std::uint32_t net;
        int bits;
    };
    static constexpr std::array<Range, 14> kBlocked{{
        {0x00000000U, 8},   // 0.0.0.0/8
        {0x0A000000U, 8},   // 10/8
        {0x64400000U, 10},  // 100.64/10 (CGNAT)
        {0x7F000000U, 8},   // 127/8
        {0xA9FE0000U, 16},  // 169.254/16 (link-local, metadane chmury)
        {0xAC100000U, 12},  // 172.16/12
        {0xC0000000U, 24},  // 192.0.0/24
        {0xC0000200U, 24},  // 192.0.2/24 (dokumentacja)
        {0xC0A80000U, 16},  // 192.168/16
        {0xC6120000U, 15},  // 198.18/15 (testy wydajności)
        {0xC6336400U, 24},  // 198.51.100/24 (dokumentacja)
        {0xCB007100U, 24},  // 203.0.113/24 (dokumentacja)
        {0xE0000000U, 4},   // 224/4 (multicast)
        {0xF0000000U, 4},   // 240/4 (zarezerwowane, rozgłoszenie)
    }};
    const std::uint32_t x = a.to_uint();
    return std::ranges::none_of(kBlocked, [x](const Range& r) {
        const std::uint32_t mask = ~std::uint32_t{0} << static_cast<unsigned>(32 - r.bits);
        return (x & mask) == r.net;
    });
}

NetResult<std::vector<asio::ip::address>> resolve_checked(const PublicHttpsOptions& o,
                                                          const std::string& host) {
    std::vector<asio::ip::address> addresses;
    if (o.resolve) {
        addresses = o.resolve(host);
    } else {
        asio::io_context ioc;
        tcp::resolver resolver(ioc);
        boost::system::error_code ec;
        const auto results = resolver.resolve(host, "443", ec);
        if (ec) {
            return fail(NetErrc::unreachable, "nie można ustalić adresu " + host);
        }
        for (const auto& entry : results) {
            addresses.push_back(entry.endpoint().address());
        }
    }
    if (addresses.empty()) {
        return fail(NetErrc::unreachable, "brak adresów dla " + host);
    }
    // Każdy adres musi być dozwolony: nazwa z jednym adresem prywatnym jest odrzucana w całości.
    for (const auto& a : addresses) {
        if (!(o.address_allowed ? o.address_allowed(a) : is_public_address(a))) {
            return fail(NetErrc::blocked, "adres spoza internetu publicznego dla " + host);
        }
    }
    return addresses;
}

}  // namespace

bool is_public_address(const asio::ip::address& address) {
    if (address.is_v4()) {
        return v4_public(address.to_v4());
    }
    const asio::ip::address_v6 v6 = address.to_v6();
    if (v6.is_v4_mapped()) {
        return v4_public(asio::ip::make_address_v4(asio::ip::v4_mapped, v6));
    }
    if (v6.is_unspecified() || v6.is_loopback() || v6.is_link_local() || v6.is_site_local() ||
        v6.is_multicast()) {
        return false;
    }
    const auto b = v6.to_bytes();
    const bool ula = (b[0] & 0xFEU) == 0xFCU;                                       // fc00::/7
    const bool doc = b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0D && b[3] == 0xB8;  // 2001:db8::/32
    const bool six_to_four = b[0] == 0x20 && b[1] == 0x02;  // 2002::/16 (zawiera IPv4)
    const bool nat64 = b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xFF && b[3] == 0x9B;  // 64:ff9b::/96
    const bool v4_compat = std::all_of(b.begin(), b.begin() + 12, [](unsigned char c) { return c == 0; });
    return !(ula || doc || six_to_four || nat64 || v4_compat);
}

namespace {

// Połączenie TLS z własną pętlą zdarzeń: z puli bierze je jeden wątek naraz.
struct PooledConn {
    explicit PooledConn(ssl::context& ctx) : stream(ioc, ctx) {}
    asio::io_context ioc;
    beast::ssl_stream<beast::tcp_stream> stream;
};

}  // namespace

struct PublicHttpsClient::Shared {
    explicit Shared(const PublicHttpsOptions& o) : ctx(ssl::context::tls_client) {
        SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_2_VERSION);
        X509_STORE* store = SSL_CTX_get_cert_store(ctx.native_handle());
        detail::add_roots(store, o.extra_ca_pem);
        ctx.set_verify_mode(ssl::verify_peer);
    }

    ssl::context ctx;  // tylko do odczytu po konstrukcji: wspólny dla wątków
    std::mutex mu;
    std::condition_variable cv;
    std::size_t active = 0;
    std::map<std::string, Clock::time_point> next_start;
    std::atomic<bool> stopping{false};
    std::set<PooledConn*> running;  // pod `mu`: połączenia, które `cancel` ma zamknąć

    // `keep_alive`: wolne połączenia host:port jednej grupy (`connection_group`); inna grupa czyści pulę.
    std::mutex pool_mu;
    std::string pool_group;
    std::multimap<std::string, std::unique_ptr<PooledConn>> idle;
};

namespace {

// Miejsce w limicie równoczesnych żądań i termin startu wg odstępu na host; zwalniane w destruktorze.
class Slot {
public:
    template <class Shared>
    Slot(Shared& s, const std::string& host, const PublicHttpsOptions& o)
        : release_([&s] {
              {
                  const std::lock_guard lock(s.mu);
                  --s.active;
              }
              s.cv.notify_all();  // na `cv` czekają też żądania z odstępem na host
          }) {
        std::unique_lock lock(s.mu);
        s.cv.wait(lock, [&] { return s.stopping || s.active < std::max<std::size_t>(o.max_connections, 1); });
        ++s.active;
        Clock::time_point& next = s.next_start[host];
        const Clock::time_point start = std::max(Clock::now(), next);
        next = start + o.min_interval;
        s.cv.wait_until(lock, start, [&] { return s.stopping.load(); });
    }
    Slot(const Slot&) = delete;
    Slot& operator=(const Slot&) = delete;
    Slot(Slot&&) = delete;
    Slot& operator=(Slot&&) = delete;
    ~Slot() { release_(); }

private:
    std::function<void()> release_;
};

std::unexpected<NetError> canceled() {
    return fail(NetErrc::unreachable, "przerwane: program się zamyka");
}

// Połączenie widoczne dla `cancel` na czas żądania.
template <class Shared>
class Running {
public:
    Running(Shared& s, PooledConn* conn) : shared_(s), conn_(conn) {
        const std::lock_guard lock(s.mu);
        started_ = !s.stopping;
        if (started_) {
            s.running.insert(conn);
        }
    }
    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;
    Running(Running&&) = delete;
    Running& operator=(Running&&) = delete;
    ~Running() {
        const std::lock_guard lock(shared_.mu);
        shared_.running.erase(conn_);
    }
    [[nodiscard]] bool started() const { return started_; }

private:
    Shared& shared_;
    PooledConn* conn_;
    bool started_ = false;
};

template <class Body, class Shared, class Prepare>
NetResult<http::response<Body>> hop(Shared& s, const PublicHttpsOptions& o, const Url& url,
                                    const std::vector<asio::ip::address>& addresses,
                                    const http::request<http::string_body>& req, std::uint64_t limit,
                                    Prepare& prepare, const std::string& group,
                                    const std::function<void(std::uint64_t, std::uint64_t)>& progress) {
    const std::string key = url.host + ":" + std::to_string(url.port);
    std::unique_ptr<PooledConn> conn;
    if (o.keep_alive) {
        const std::lock_guard lock(s.pool_mu);
        if (s.pool_group != group) {  // inna gra: jej połączenia nie są używane ponownie
            s.idle.clear();
            s.pool_group = group;
        }
        if (const auto it = s.idle.find(key); it != s.idle.end()) {
            conn = std::move(it->second);
            s.idle.erase(it);
        }
    }
    const bool idempotent = req.method() == http::verb::get || req.method() == http::verb::head;
    for (;;) {
        const bool reused = conn != nullptr;
        if (!reused) {
            conn = std::make_unique<PooledConn>(s.ctx);
            SSL* ssl_handle = conn->stream.native_handle();
            SSL_set_tlsext_host_name(ssl_handle, url.host.c_str());
            SSL_set_hostflags(ssl_handle, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            if (SSL_set1_host(ssl_handle, url.host.c_str()) != 1) {
                return fail(NetErrc::tls, "TLS: nie można ustawić nazwy hosta do weryfikacji");
            }
        }
        auto& stream = conn->stream;
        std::vector<tcp::endpoint> endpoints;
        endpoints.reserve(addresses.size());
        for (const auto& a : addresses) {
            endpoints.emplace_back(a, url.port);
        }
        http::response_parser<Body> parser;
        parser.body_limit(limit);
        parser.skip(req.method() == http::verb::head);  // `Content-Length` bez treści
        if (auto ready = prepare(parser); !ready) {
            return std::unexpected(std::move(ready.error()));
        }
        NetResult<http::response<Body>> result = fail(NetErrc::unreachable, "nie rozpoczęto");
        bool keep = false;
        asio::co_spawn(
            conn->ioc,
            [&]() -> asio::awaitable<void> {
                beast::get_lowest_layer(stream).expires_after(o.timeout);
                if (!reused) {
                    auto [cec, ep] =
                        co_await beast::get_lowest_layer(stream).async_connect(endpoints, kTuple);
                    if (cec) {
                        result = fail(cec == beast::error::timeout ? NetErrc::timeout : NetErrc::unreachable,
                                      "połączenie z " + url.host + ": " + es::common::error_text(cec));
                        co_return;
                    }
                    boost::system::error_code
                        nec;  // 7-20: bez tego każdy zapis czekał ok. 45 ms na potwierdzenie pakietu
                    std::ignore = beast::get_lowest_layer(stream).socket().set_option(
                        asio::ip::tcp::no_delay(true), nec);
                    auto [hec] = co_await stream.async_handshake(ssl::stream_base::client, kTuple);
                    if (hec) {
                        result = hec == beast::error::timeout
                                     ? fail(NetErrc::timeout, "TLS: przekroczony czas")
                                     : fail(NetErrc::tls,
                                            "TLS z " + url.host + ": " + es::common::error_text(hec));
                        co_return;
                    }
                }
                auto [wec, wn] = co_await http::async_write(stream, req, kTuple);
                if (wec) {
                    result = fail(wec == beast::error::timeout ? NetErrc::timeout : NetErrc::protocol,
                                  "wysyłanie: " + es::common::error_text(wec));
                    co_return;
                }
                beast::flat_buffer buffer;
                const auto rec = co_await detail::read_response(stream, buffer, parser, o.timeout,
                                                                o.total_timeout, progress);
                if (rec) {
                    result = rec == http::error::body_limit ? fail(NetErrc::too_large, "odpowiedź za duża")
                             : rec == beast::error::timeout
                                 ? fail(NetErrc::timeout, "odpowiedź: przekroczony czas")
                                 : fail(NetErrc::protocol, "odpowiedź: " + es::common::error_text(rec));
                    co_return;
                }
                result = parser.release();
                keep = o.keep_alive && result->keep_alive() && buffer.size() == 0;
                if (!keep) {
                    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
                    auto [sec] = co_await stream.async_shutdown(kTuple);
                    (void)sec;  // serwer może zamknąć połączenie pierwszy
                }
            },
            [](const std::exception_ptr& e) {
                if (e) {
                    std::rethrow_exception(e);
                }
            });
        {
            const Running guard(s, conn.get());
            if (!guard.started()) {
                return canceled();
            }
            conn->ioc.restart();
            conn->ioc.run();
        }
        if (!result && s.stopping) {
            return canceled();
        }
        if (!result && reused && idempotent && result.error().code == NetErrc::protocol) {
            conn.reset();  // połączenie z puli zamknięte przez serwer: raz na nowym
            continue;
        }
        if (keep) {
            const std::lock_guard lock(s.pool_mu);
            if (s.pool_group == group && s.idle.count(key) < std::max<std::size_t>(o.max_connections, 1)) {
                s.idle.emplace(key, std::move(conn));
            }
        }
        return result;
    }
}

bool is_redirect(unsigned status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

template <class Body, class Shared, class Prepare>
NetResult<http::response<Body>> run(Shared& shared, const PublicHttpsOptions& o, const PublicRequest& request,
                                    std::uint64_t limit, Prepare prepare) {
    for (const auto& [name, value] : request.headers) {
        if (name.empty() || has_control(name) || value.find_first_of("\r\n") != std::string::npos) {
            return fail(NetErrc::blocked, "niedozwolony nagłówek");
        }
    }
    auto url = parse_url(request.url);
    if (!url) {
        return std::unexpected(std::move(url.error()));
    }
    http::verb method = request.method;
    std::string body = request.body;
    bool send_authorization = true;
    for (int redirects = 0;; ++redirects) {
        if (!host_allowed(url->host, o.allowed_hosts)) {
            return fail(NetErrc::blocked, "host spoza allowlisty: " + url->host);
        }
        if (shared.stopping) {
            return canceled();
        }
        auto addresses = resolve_checked(o, url->host);
        if (!addresses) {
            return std::unexpected(std::move(addresses.error()));
        }
        http::request<http::string_body> req{method, url->target, 11};
        req.set(http::field::host,
                url->port == 443 ? url->host : url->host + ":" + std::to_string(url->port));
        req.set(http::field::user_agent, std::string("EmuStart/") + std::string(common::kVersion));
        for (const auto& [name, value] : request.headers) {
            if (send_authorization || !iequals(name, "authorization")) {
                req.set(name, value);
            }
        }
        if (!body.empty()) {
            req.set(http::field::content_type, request.content_type);
            req.body() = body;
        }
        req.prepare_payload();
        NetResult<http::response<Body>> res = fail(NetErrc::unreachable, "nie rozpoczęto");
        {
            const Slot slot(shared, url->host, o);
            res = hop<Body>(shared, o, *url, *addresses, req, limit, prepare, request.connection_group,
                            request.progress);
        }
        if (!res || !is_redirect(res->result_int())) {
            return res;
        }
        if (redirects >= o.max_redirects) {
            return fail(NetErrc::blocked, "za dużo przekierowań");
        }
        const std::string_view location = (*res)[http::field::location];
        if (location.empty()) {
            return fail(NetErrc::protocol, "przekierowanie bez Location");
        }
        auto next =
            location.starts_with("/") && !location.starts_with("//")
                ? parse_url("https://" + url->host + ":" + std::to_string(url->port) + std::string(location))
                : parse_url(location);
        if (!next) {
            return std::unexpected(std::move(next.error()));
        }
        if (next->host != url->host || next->port != url->port) {
            send_authorization = false;  // poświadczenia nie idą do innego hosta
        }
        if (res->result_int() == 303 || (res->result_int() <= 302 && method == http::verb::post)) {
            method = http::verb::get;
            body.clear();
        }
        url = std::move(next);
    }
}

}  // namespace

namespace {

template <class T>
void trace(const PublicRequest& request, common::diag::Clock::time_point start, const NetResult<T>& res,
           std::uint64_t bytes) {
    namespace diag = common::diag;
    diag::line("internet " + std::string(http::to_string(request.method)) + ' ' + diag::address(request.url) +
               ": " +
               (res ? std::to_string(res->result_int()) + ", " + diag::amount(bytes, diag::ms_since(start))
                    : "błąd po " + std::to_string(diag::ms_since(start)) + " ms: " + res.error().message));
}

}  // namespace

PublicHttpsClient::PublicHttpsClient(PublicHttpsOptions options)
    : options_(std::move(options)), shared_(std::make_shared<Shared>(options_)) {}

void PublicHttpsClient::cancel() {
    const std::lock_guard lock(shared_->mu);
    shared_->stopping = true;
    for (PooledConn* conn : shared_->running) {
        asio::post(conn->ioc, [conn] { beast::get_lowest_layer(conn->stream).close(); });
    }
    shared_->cv.notify_all();
}

NetResult<Response> PublicHttpsClient::send(const PublicRequest& request) {
    const auto start = common::diag::Clock::now();
    auto res = run<http::string_body>(*shared_, options_, request, options_.max_response_bytes,
                                      [](auto&) -> NetResult<void> { return {}; });
    if (common::diag::on()) {
        trace(request, start, res, res ? res->body().size() : 0);
    }
    return res;
}

NetResult<Response> PublicHttpsClient::send_to_file(const PublicRequest& request,
                                                    const std::filesystem::path& file,
                                                    std::uint64_t max_bytes) {
    const std::u8string path = file.u8string();
    const auto start = common::diag::Clock::now();
    auto res =
        run<http::file_body>(*shared_, options_, request, max_bytes, [&](auto& parser) -> NetResult<void> {
            beast::error_code ec;
            // Beast na Windows otwiera plik przez CreateFileW ze ścieżki UTF-8.
            parser.get().body().open(reinterpret_cast<const char*>(path.c_str()),  // NOLINT: char8_t → char
                                     beast::file_mode::write, ec);
            if (ec) {
                return fail(NetErrc::protocol, "plik docelowy: " + es::common::error_text(ec));
            }
            return {};
        });
    if (common::diag::on()) {
        std::ifstream in(file,
                         std::ios::binary | std::ios::ate);  // bez `file_size`: fałszywy alarm clang-tidy
        const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : 0;
        trace(request, start, res, size > 0 ? static_cast<std::uint64_t>(size) : 0);
    }
    if (!res) {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return std::unexpected(std::move(res.error()));
    }
    Response out;
    out.base() = res->base();
    return out;
}

}  // namespace es::net
