#include "es/crypto/ed25519.hpp"

#include <openssl/evp.h>

#include <array>
#include <cstddef>
#include <memory>

namespace es::crypto {

namespace {

struct PkeyDeleter {
    void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
};
struct CtxDeleter {
    void operator()(EVP_MD_CTX* c) const noexcept { EVP_MD_CTX_free(c); }
};

// Rząd grupy L = 2^252 + 27742317777372353535851937790883648493, little-endian (RFC 8032 §5.1).
constexpr std::array<std::uint8_t, 32> kGroupOrder = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

// RFC 8032 §5.1.7: skalar S (bajty 32..63 podpisu, little-endian) musi być mniejszy niż L.
bool scalar_is_canonical(std::span<const std::uint8_t> signature) noexcept {
    for (std::size_t i = 32; i-- > 0;) {
        const std::uint8_t s = signature[32 + i];
        if (s != kGroupOrder[i]) {
            return s < kGroupOrder[i];
        }
    }
    return false;  // S == L
}

}  // namespace

bool ed25519_verify(std::span<const std::uint8_t> public_key, std::span<const std::uint8_t> message,
                    std::span<const std::uint8_t> signature) noexcept {
    if (public_key.size() != kEd25519PublicKeySize || signature.size() != kEd25519SignatureSize) {
        return false;
    }
    if (!scalar_is_canonical(signature)) {
        return false;
    }
    const std::unique_ptr<EVP_PKEY, PkeyDeleter> key(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size()));
    if (!key) {
        return false;
    }
    const std::unique_ptr<EVP_MD_CTX, CtxDeleter> ctx(EVP_MD_CTX_new());
    if (!ctx || EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1) {
        return false;
    }
    // Pusta wiadomość: OpenSSL akceptuje wskaźnik nie-null z długością 0.
    static constexpr std::uint8_t kEmpty = 0;
    const std::uint8_t* msg = message.empty() ? &kEmpty : message.data();
    return EVP_DigestVerify(ctx.get(), signature.data(), signature.size(), msg, message.size()) == 1;
}

}  // namespace es::crypto
