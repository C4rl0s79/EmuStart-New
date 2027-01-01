#pragma once

#include "es/common/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace es::crypto {

inline constexpr std::size_t kAeadKeySize = 32;
inline constexpr std::size_t kAeadNonceSize = 12;
inline constexpr std::size_t kAeadTagSize = 16;

void wipe(std::span<std::uint8_t> data) noexcept;

// Klucz zerowany w destruktorze.
class SecretKey {
public:
    SecretKey() = default;
    SecretKey(const SecretKey&) = default;
    SecretKey& operator=(const SecretKey&) = default;
    ~SecretKey() { wipe(bytes); }

    std::array<std::uint8_t, kAeadKeySize> bytes{};
};

struct Sealed {
    std::array<std::uint8_t, kAeadNonceSize> nonce{};
    std::array<std::uint8_t, kAeadTagSize> tag{};
    std::vector<std::uint8_t> data;
};

// AES-256-GCM. Nonce jest losowany przy każdym wywołaniu, więc nie da się go powtórzyć przez pomyłkę.
[[nodiscard]] es::common::Result<Sealed> aead_seal(const SecretKey& key, std::span<const std::uint8_t> aad,
                                                   std::span<const std::uint8_t> plain);
// `crypto_failure` = zły klucz, zmienione dane albo inne `aad`.
[[nodiscard]] es::common::Result<std::vector<std::uint8_t>> aead_open(const SecretKey& key,
                                                                      std::span<const std::uint8_t> aad,
                                                                      const Sealed& sealed);

struct X25519Keypair {
    std::array<std::uint8_t, kAeadKeySize> public_key{};
    SecretKey private_key;
};
struct X25519Sealed {
    std::array<std::uint8_t, kAeadKeySize> ephemeral_public{};
    Sealed box;
};
[[nodiscard]] es::common::Result<X25519Keypair> x25519_keypair();
[[nodiscard]] es::common::Result<X25519Sealed> x25519_seal(
    std::span<const std::uint8_t, kAeadKeySize> recipient_pk, std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t> plain);
[[nodiscard]] es::common::Result<std::vector<std::uint8_t>> x25519_open(const X25519Keypair& recipient,
                                                                        std::span<const std::uint8_t> aad,
                                                                        const X25519Sealed& sealed);

struct Argon2Cost {
    std::uint32_t memory_kib = 65536;
    std::uint32_t iterations = 3;
    std::uint32_t parallelism = 4;

    friend bool operator==(const Argon2Cost&, const Argon2Cost&) = default;
};

// Argon2id v1.3 (RFC 9106). `secret` i `ad` są opcjonalne.
[[nodiscard]] es::common::Result<SecretKey> argon2id(std::span<const std::uint8_t> password,
                                                     std::span<const std::uint8_t> salt,
                                                     const Argon2Cost& cost,
                                                     std::span<const std::uint8_t> secret = {},
                                                     std::span<const std::uint8_t> ad = {});

}  // namespace es::crypto
