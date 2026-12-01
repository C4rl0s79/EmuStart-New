#include "es/crypto/spki.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <openssl/evp.h>
#include <openssl/x509.h>

namespace es::crypto {

std::optional<std::string> spki_sha256_hex(std::span<const std::uint8_t> cert_der) {
    const unsigned char* p = cert_der.data();
    X509* cert = d2i_X509(nullptr, &p, static_cast<long>(cert_der.size()));
    if (cert == nullptr) {
        return std::nullopt;
    }
    unsigned char* der = nullptr;
    const int n = i2d_PUBKEY(X509_get0_pubkey(cert), &der);
    X509_free(cert);
    if (n <= 0) {
        return std::nullopt;
    }
    const auto digest = sha256(std::span<const std::uint8_t>(der, static_cast<std::size_t>(n)));
    OPENSSL_free(der);
    return to_hex(digest);
}

}  // namespace es::crypto
