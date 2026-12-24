#pragma once

// Klient HTTPS klienta EmuStart (ARCHITECTURE §8 `es_net`, ADR 0006, ADR 0007): TLS 1.3, przypięty SHA-256
// SPKI serwera zamiast CA. Pin jest sprawdzany w handshake, więc przy niezgodnym kluczu nie wychodzi żaden
// bajt aplikacyjny (ani hasło, ani `Authorization`, R3-11, T-11): to twardy błąd bez „zaufaj nowemu”. Adresy
// serwera (LAN, Tailscale, publiczny, tunel) próbowane po kolei, także po złym pinie: poza domem adres LAN
// może należeć do cudzego urządzenia. Zły pin wygrywa z innymi błędami, gdy żaden adres nie zadziałał;
// ponowienia z rosnącym opóźnieniem tylko dla błędów sieci. Bez logiki biznesowej i bez Qt.

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/verb.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace es::net {

struct Endpoint {
    std::string host;  // adres IP albo nazwa
    std::uint16_t port = 0;
    // Adres za tunelem (ADR 0007): zwykły certyfikat na `host` zamiast pinu, `Host` = `host`. TLS kończy
    // pośrednik.
    bool ca = false;
    friend bool operator==(const Endpoint&, const Endpoint&) = default;
};

struct HttpsOptions {
    std::chrono::milliseconds timeout{10'000};  // połączenie z żądaniem; potem cisza w odpowiedzi
    std::size_t max_response_bytes = std::size_t{16} << 20U;  // treść odpowiedzi
    int rounds = 3;                                           // przejścia przez listę adresów
    std::chrono::milliseconds backoff{500};                   // przed 2. przejściem; potem ×2
    std::function<void(std::chrono::milliseconds)> sleep;     // puste = std::this_thread::sleep_for
    // Adresy dla nazwy hosta (testy: atrapa); puste = DNS systemu. Obowiązuje limit `timeout`.
    std::function<std::vector<boost::asio::ip::tcp::endpoint>(const std::string&, std::uint16_t)> resolve;
    std::string extra_ca_pem;  // dodatkowe CA dla adresów `ca` (testy)
};

enum class NetErrc {
    unreachable,   // żaden adres nie odpowiedział (połączenie)
    timeout,       // przekroczony limit czasu
    pin_mismatch,  // klucz serwera inny niż przypięty: twardy błąd, bez ponowień
    tls,           // inny błąd TLS (np. brak TLS 1.3)
    too_large,     // odpowiedź ponad limit
    protocol,      // niepoprawna odpowiedź HTTP
    blocked,       // host, schemat, adres albo przekierowanie poza polityką (T-52), bez połączenia
};

struct NetError {
    NetErrc code = NetErrc::unreachable;
    std::string message;
};

template <class T>
using NetResult = std::expected<T, NetError>;

struct Request {
    boost::beast::http::verb method = boost::beast::http::verb::get;
    std::string target;                             // np. "/api/v1/info"
    std::string body;                               // pusty = bez treści
    std::optional<std::string> bearer;              // access_token (tylko w nagłówku, nigdy w URL)
    std::string range;                              // np. "bytes=0-99"; pusty = całość
    std::string content_type = "application/json";  // treści `body`
};

using Response = boost::beast::http::response<boost::beast::http::string_body>;

class HttpsClient {
public:
    // `spki_sha256` = 64 znaki hex (pin z kodu albo QR rejestracji, nigdy z `/info`); `host_header` = nazwa
    // serwera dla nagłówka `Host` (jedna z `hosts` w konfiguracji serwera).
    HttpsClient(std::vector<Endpoint> endpoints, std::string spki_sha256, std::string host_header,
                HttpsOptions options = {});

    // Odpowiedź HTTP każdego statusu (4xx/5xx to też odpowiedź); błąd tylko dla sieci, TLS i protokołu.
    // Bezpieczne z wielu wątków naraz: każde żądanie ma własne połączenie. Po wysłaniu żądania ponawiane
    // tylko GET, HEAD i PUT: POST/DELETE mógł już zadziałać na serwerze (np. token wydawany raz, R3-06).
    // `max_rounds` skraca `HttpsOptions::rounds` dla tego żądania.
    [[nodiscard]] NetResult<Response> send(const Request& request,
                                           int max_rounds = std::numeric_limits<int>::max());

    // Adres, który odpowiedział ostatnio (próbowany jako pierwszy przy następnym żądaniu).
    [[nodiscard]] const Endpoint& preferred() const { return endpoints_.at(preferred_->load()); }

private:
    [[nodiscard]] NetResult<Response> send_rounds(const Request& request, int max_rounds);
    // `sent` = żądanie (choćby częściowo) wyszło do serwera.
    [[nodiscard]] NetResult<Response> attempt(const Endpoint& endpoint, const Request& request,
                                              bool& sent) const;
    [[nodiscard]] NetResult<std::vector<boost::asio::ip::tcp::endpoint>> resolve(
        const Endpoint& endpoint) const;

    std::vector<Endpoint> endpoints_;
    std::string spki_sha256_;
    std::string host_header_;
    HttpsOptions options_;
    // Wspólne dla wątków pobierania; w unique_ptr, żeby klient zostawał przenośny (move).
    std::unique_ptr<std::atomic<std::size_t>> preferred_ = std::make_unique<std::atomic<std::size_t>>(0);
    struct DnsPool;
    std::shared_ptr<DnsPool> dns_;
};

}  // namespace es::net
