#pragma once

// Klient HTTPS do usług zewnętrznych (ADR 0001 „Sieć wychodząca”, T-52, R5-02; ADR 0020 — pobieranie awaryjne
// grafik przez klienta). Zaufane CA z magazynu Windows `ROOT`, weryfikacja łańcucha i nazwy hosta, TLS 1.2+.
// Każdy skok (także przekierowanie) przechodzi przez allowlistę hostów, wyłącznie `https`, i kontrolę adresów
// po DNS: połączenie idzie tylko do sprawdzonych adresów (bez drugiego rozwiązywania nazwy). Limit tempa na
// host i limit równoczesnych żądań klienta. Bez logiki biznesowej i bez Qt.

#include "es/net/https_client.hpp"

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http/verb.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace es::net {

struct PublicHttpsOptions {
    // Dokładna nazwa ("api.gog.com") albo poddomeny ("*.gog-cdn.com"; sama domena nie pasuje).
    std::vector<std::string> allowed_hosts;
    std::chrono::milliseconds timeout{30'000};  // na jeden skok do wysłania żądania; potem cisza w odpowiedzi
    std::chrono::milliseconds total_timeout{0};  // cała odpowiedź razem; 0 = tylko limit ciszy (duże pliki)
    std::size_t max_response_bytes = std::size_t{16} << 20U;
    int max_redirects = 3;
    std::chrono::milliseconds min_interval{0};  // odstęp między startami żądań do jednego hosta
    std::size_t max_connections = 4;            // równoczesne żądania tego klienta (wszystkie hosty)
    // Utrzymanie połączeń (keep-alive): po odpowiedzi połączenie wraca do puli i obsługuje następne żądanie
    // do tego hosta tej samej grupy (`PublicRequest::connection_group`); GET na połączeniu, które serwer
    // zdążył zamknąć, idzie raz jeszcze nowym połączeniem.
    bool keep_alive = false;
    // Tylko testy: dodatkowy zaufany certyfikat PEM, własne rozwiązywanie nazw i polityka adresów
    // (puste = DNS systemu i `is_public_address`).
    std::string extra_ca_pem;
    std::function<std::vector<boost::asio::ip::address>(const std::string& host)> resolve;
    std::function<bool(const boost::asio::ip::address&)> address_allowed;
};

struct PublicRequest {
    boost::beast::http::verb method = boost::beast::http::verb::get;
    std::string url;  // https://host[:port]/ścieżka?zapytanie
    std::vector<std::pair<std::string, std::string>>
        headers;  // np. Range; `Authorization` nie idzie do innego hosta
    std::string body;
    std::string content_type;  // gdy jest treść (np. application/x-www-form-urlencoded)
    // `keep_alive`: żądanie innej grupy niż poprzednie zamyka wolne połączenia (pobieranie GOG: osobne
    // połączenia dla każdej gry).
    std::string connection_group;
    // Postęp treści odpowiedzi 200 o znanym rozmiarze (pobrane, całość); w wątku wywołującym, po każdej
    // porcji.
    std::function<void(std::uint64_t, std::uint64_t)> progress;
};

// Adres w internecie publicznym: nie loopback, RFC 1918, CGNAT 100.64/10, link-local, multicast,
// nieokreślony, zarezerwowany, dokumentacyjny, IPv6 ULA/link-local/site-local, ani IPv4 zmapowany w IPv6 z
// takich zakresów.
[[nodiscard]] bool is_public_address(const boost::asio::ip::address& address);

class PublicHttpsClient {
public:
    explicit PublicHttpsClient(PublicHttpsOptions options);

    // Odpowiedź po przekierowaniach (≤ `max_redirects`); 4xx/5xx to też odpowiedź. Bezpieczne z wielu wątków.
    [[nodiscard]] NetResult<Response> send(const PublicRequest& request);

    // Jak `send`, ale treść ostatniej odpowiedzi trafia do `file` (nadpisany), do `max_bytes`; zwrócona
    // odpowiedź ma pustą treść. Przy błędzie plik jest usuwany.
    [[nodiscard]] NetResult<Response> send_to_file(const PublicRequest& request,
                                                   const std::filesystem::path& file,
                                                   std::uint64_t max_bytes);

    // Zamykanie programu: trwające żądania kończą się błędem od razu, następne nie ruszają. Z dowolnego
    // wątku.
    void cancel();

private:
    struct Shared;
    PublicHttpsOptions options_;
    std::shared_ptr<Shared> shared_;
};

}  // namespace es::net
