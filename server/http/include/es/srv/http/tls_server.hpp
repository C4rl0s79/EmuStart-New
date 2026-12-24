#pragma once

// Transport sieciowego API (ADR 0006, 0007; THREAT-MODEL R3-15, T-13, T-19): TLS 1.3, nasłuchy prywatne
// i opcjonalny publiczny, limity połączeń, czasów, nagłówków i treści. Każde żądanie trafia do `Dispatcher`
// ze strefą nasłuchu, z którego przyszło (nigdy z nagłówka).

#include "es/srv/http/events.hpp"
#include "es/srv/http/http.hpp"

#include <boost/asio/ip/tcp.hpp>

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace es::srv::http {

struct Listener {
    boost::asio::ip::tcp::endpoint endpoint;  // port 0 = wybierz wolny (testy)
    api::NetworkZone zone = api::NetworkZone::private_;
};

struct PublicLimits {
    std::size_t max_connections = 32;
    std::size_t max_per_address = 4;
    std::size_t max_requests_per_second = 10;
};

// Czasy i limity kanału zdarzeń (events.md §2, §4.11, §5); w testach skracane.
struct EventsOptions {
    std::chrono::milliseconds auth_timeout{5'000};
    std::chrono::milliseconds heartbeat{30'000};
    std::chrono::milliseconds watchdog{1'000};  // okres sprawdzania terminów połączenia
    std::chrono::milliseconds write_stall{30'000};
    std::chrono::milliseconds tick{250};
    std::chrono::milliseconds revalidate{1'000};
    std::size_t max_client_frames_per_second = 10;
};

struct TlsServerOptions {
    std::vector<Listener> listeners;
    std::string cert_pem;
    std::string key_pem;
    unsigned threads = 2;
    std::size_t max_header_bytes = std::size_t{16} * 1024U;
    std::chrono::milliseconds handshake_timeout{10'000};
    std::chrono::milliseconds idle_timeout{30'000};
    PublicLimits public_limits;
    // Nazwa tunelu (`public.tunnel_host`). Tunel łączy się z loopbacka na nasłuchu publicznym; tylko wtedy i
    // tylko przy tym `Host` adres gościa pochodzi z `CF-Connecting-IP`. Strefa zostaje publiczna.
    std::string tunnel_host;
    EventsOptions events;
    // Sprzątanie bazy (np. `AuthService::purge_expired`), wołane co `maintenance_period` pod `db_mutex`.
    std::function<void()> maintenance;
    std::chrono::milliseconds maintenance_period{60LL * 60 * 1000};
    // Udane żądanie, które mogło zmienić bazę; wołane z wątków nasłuchu.
    std::function<void()> changed;
};

class TlsServer {
public:
    // Dyspozytor i hub korzystają z jednej bazy: każde żądanie i każdy takt hubu bierze `hub.db_mutex()`.
    [[nodiscard]] static std::expected<std::unique_ptr<TlsServer>, std::string> start(
        TlsServerOptions options, Dispatcher& dispatcher, EventHub& hub);
    TlsServer(const TlsServer&) = delete;
    TlsServer& operator=(const TlsServer&) = delete;
    ~TlsServer();

    void stop() noexcept;
    // Rzeczywiste adresy nasłuchów w kolejności `listeners` (port po wybraniu wolnego).
    [[nodiscard]] std::vector<boost::asio::ip::tcp::endpoint> bound() const;

    struct Impl;

private:
    explicit TlsServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace es::srv::http
