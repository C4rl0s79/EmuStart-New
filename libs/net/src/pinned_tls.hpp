#pragma once

// Wewnętrzne dla es_net: kontekst TLS 1.3 klienta z przypiętym SHA-256 SPKI (ADR 0006, T-11, T-12) zamiast
// CA. Wspólny dla HTTPS i WebSocket, żeby reguła pinu była w jednym miejscu.

#include "es/crypto/ct.hpp"
#include "es/crypto/spki.hpp"

#include <boost/asio/ssl.hpp>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <optional>
#include <span>
#include <string>

namespace es::net::detail {

// `pin_failed` (żyje dłużej niż połączenie) dostaje true, gdy certyfikat serwera ma inny klucz niż
// `spki_sha256`.
inline void pin_context(boost::asio::ssl::context& ctx, const std::string& spki_sha256, bool& pin_failed) {
    SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_3_VERSION);
    ctx.set_verify_mode(boost::asio::ssl::verify_peer);
    ctx.set_verify_callback([&spki_sha256, &pin_failed](bool /*preverified*/,
                                                        boost::asio::ssl::verify_context& vc) {
        X509_STORE_CTX* store = vc.native_handle();
        if (X509_STORE_CTX_get_error_depth(store) != 0) {
            return true;  // decyduje certyfikat serwera (głębokość 0)
        }
        X509* cert = X509_STORE_CTX_get_current_cert(store);
        unsigned char* der = nullptr;
        const int n = cert != nullptr ? i2d_X509(cert, &der) : 0;
        std::optional<std::string> pin;
        if (n > 0) {
            pin = crypto::spki_sha256_hex(std::span<const std::uint8_t>(der, static_cast<std::size_t>(n)));
            OPENSSL_free(der);
        }
        const bool ok = pin && crypto::ct_equal(*pin, spki_sha256);
        pin_failed = pin_failed || !ok;
        return ok;
    });
}

}  // namespace es::net::detail
