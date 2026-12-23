#pragma once

// Wewnętrzne dla es_net: zwykła weryfikacja certyfikatu (CA z magazynu Windows i nazwa hosta) dla usług
// zewnętrznych i dla adresu serwera za tunelem (ADR 0007), gdzie TLS kończy pośrednik, więc pin serwera nie
// zadziała.

#include <boost/asio/ssl.hpp>
#include <openssl/ssl.h>

#include <string>

namespace es::net::detail {

// CA z magazynu Windows oraz `extra_pem` (testy).
void add_roots(X509_STORE* store, const std::string& extra_pem);

// TLS ≥ 1.2, obowiązkowa weryfikacja łańcucha. Magazyn CA wczytany raz na proces.
void ca_context(boost::asio::ssl::context& ctx, const std::string& extra_pem);

// SNI i nazwa, na którą musi być wystawiony certyfikat; false = błąd OpenSSL (nie wolno się łączyć).
[[nodiscard]] bool expect_host(SSL* ssl, const std::string& host);

}  // namespace es::net::detail
