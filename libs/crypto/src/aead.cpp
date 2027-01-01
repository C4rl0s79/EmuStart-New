#include "es/crypto/aead.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/random.hpp"

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>

#include <limits>
#include <memory>
#include <utility>

namespace es::crypto {

namespace {

using es::common::Errc;
using es::common::fail;

struct CipherDeleter {
    void operator()(EVP_CIPHER_CTX* c) const noexcept { EVP_CIPHER_CTX_free(c); }
};
struct KdfDeleter {
    void operator()(EVP_KDF* k) const noexcept { EVP_KDF_free(k); }
    void operator()(EVP_KDF_CTX* c) const noexcept { EVP_KDF_CTX_free(c); }
};
using Cipher = std::unique_ptr<EVP_CIPHER_CTX, CipherDeleter>;

bool fits(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) noexcept {
    constexpr auto kMax = static_cast<std::size_t>(std::numeric_limits<int>::max()) - kAeadTagSize;
    return a.size() <= kMax && b.size() <= kMax;
}

}  // namespace

void wipe(std::span<std::uint8_t> data) noexcept {
    OPENSSL_cleanse(data.data(), data.size());
}

es::common::Result<Sealed> aead_seal(const SecretKey& key, std::span<const std::uint8_t> aad,
                                     std::span<const std::uint8_t> plain) {
    if (!fits(aad, plain)) {
        return fail(Errc::invalid_argument, "aead_seal: za duże dane");
    }
    Sealed out;
    if (auto r = random_fill(out.nonce); !r) {
        return std::unexpected(std::move(r.error()));
    }
    out.data.resize(plain.size());
    std::array<std::uint8_t, kAeadTagSize> rest{};
    int n = 0;
    const Cipher ctx(EVP_CIPHER_CTX_new());
    if (!ctx ||
        EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes.data(), out.nonce.data()) != 1 ||
        (!aad.empty() &&
         EVP_EncryptUpdate(ctx.get(), nullptr, &n, aad.data(), static_cast<int>(aad.size())) != 1) ||
        (!plain.empty() && EVP_EncryptUpdate(ctx.get(), out.data.data(), &n, plain.data(),
                                             static_cast<int>(plain.size())) != 1) ||
        EVP_EncryptFinal_ex(ctx.get(), rest.data(), &n) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, static_cast<int>(out.tag.size()),
                            out.tag.data()) != 1) {
        return fail(Errc::crypto_failure, "aead_seal nie powiodło się");
    }
    return out;
}

es::common::Result<std::vector<std::uint8_t>> aead_open(const SecretKey& key,
                                                        std::span<const std::uint8_t> aad,
                                                        const Sealed& sealed) {
    if (!fits(aad, sealed.data)) {
        return fail(Errc::invalid_argument, "aead_open: za duże dane");
    }
    std::vector<std::uint8_t> out(sealed.data.size());
    std::array<std::uint8_t, kAeadTagSize> tag = sealed.tag;
    std::array<std::uint8_t, kAeadTagSize> rest{};
    int n = 0;
    const Cipher ctx(EVP_CIPHER_CTX_new());
    if (!ctx ||
        EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes.data(), sealed.nonce.data()) !=
            1 ||
        (!aad.empty() &&
         EVP_DecryptUpdate(ctx.get(), nullptr, &n, aad.data(), static_cast<int>(aad.size())) != 1) ||
        (!out.empty() && EVP_DecryptUpdate(ctx.get(), out.data(), &n, sealed.data.data(),
                                           static_cast<int>(sealed.data.size())) != 1) ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, static_cast<int>(tag.size()), tag.data()) !=
            1 ||
        EVP_DecryptFinal_ex(ctx.get(), rest.data(), &n) != 1) {
        wipe(out);  // dane bez potwierdzonego znacznika nie wychodzą na zewnątrz
        return fail(Errc::crypto_failure, "aead_open: dane odrzucone");
    }
    return out;
}

es::common::Result<SecretKey> argon2id(std::span<const std::uint8_t> password,
                                       std::span<const std::uint8_t> salt, const Argon2Cost& cost,
                                       std::span<const std::uint8_t> secret,
                                       std::span<const std::uint8_t> ad) {
    const std::unique_ptr<EVP_KDF, KdfDeleter> kdf(EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr));
    const std::unique_ptr<EVP_KDF_CTX, KdfDeleter> ctx(kdf ? EVP_KDF_CTX_new(kdf.get()) : nullptr);
    if (!ctx) {
        return fail(Errc::crypto_failure, "argon2id niedostępne");
    }
    Argon2Cost c = cost;
    const auto octets = [](const char* name, std::span<const std::uint8_t> v) {
        return OSSL_PARAM_construct_octet_string(name, const_cast<std::uint8_t*>(v.data()),  // NOLINT: API C
                                                 v.size());
    };
    std::vector<OSSL_PARAM> params = {
        octets(OSSL_KDF_PARAM_PASSWORD, password), octets(OSSL_KDF_PARAM_SALT, salt),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &c.memory_kib),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &c.iterations),
        OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &c.parallelism)};
    if (!secret.empty()) {
        params.push_back(octets(OSSL_KDF_PARAM_SECRET, secret));
    }
    if (!ad.empty()) {
        params.push_back(octets(OSSL_KDF_PARAM_ARGON2_AD, ad));
    }
    params.push_back(OSSL_PARAM_construct_end());
    SecretKey out;
    if (EVP_KDF_derive(ctx.get(), out.bytes.data(), out.bytes.size(), params.data()) != 1) {
        return fail(Errc::crypto_failure, "argon2id nie powiodło się");
    }
    return out;
}

namespace {
struct PkeyDeleter {
    void operator()(EVP_PKEY* k) const noexcept { EVP_PKEY_free(k); }
    void operator()(EVP_PKEY_CTX* c) const noexcept { EVP_PKEY_CTX_free(c); }
};
using Pkey = std::unique_ptr<EVP_PKEY, PkeyDeleter>;
using PkeyCtx = std::unique_ptr<EVP_PKEY_CTX, PkeyDeleter>;

es::common::Result<SecretKey> x25519_derive_aes(const SecretKey& my_sk,
                                                std::span<const std::uint8_t, kAeadKeySize> peer_pk,
                                                std::span<const std::uint8_t, kAeadKeySize> ephem_pk,
                                                std::span<const std::uint8_t, kAeadKeySize> recip_pk) {
    const Pkey priv(
        EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, my_sk.bytes.data(), my_sk.bytes.size()));
    const Pkey pub(EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, peer_pk.data(), peer_pk.size()));
    const PkeyCtx ctx(priv && pub ? EVP_PKEY_CTX_new(priv.get(), nullptr) : nullptr);
    if (!ctx || EVP_PKEY_derive_init(ctx.get()) != 1 || EVP_PKEY_derive_set_peer(ctx.get(), pub.get()) != 1) {
        return fail(Errc::crypto_failure, "x25519 derive init");
    }
    std::array<std::uint8_t, kAeadKeySize> shared{};
    std::size_t len = shared.size();
    if (EVP_PKEY_derive(ctx.get(), shared.data(), &len) != 1 || len != shared.size()) {
        wipe(shared);
        return fail(Errc::crypto_failure, "x25519 derive");
    }
    std::array<std::uint8_t, kAeadKeySize * 3> material{};
    std::ranges::copy(shared, material.begin());
    std::ranges::copy(ephem_pk, material.begin() + kAeadKeySize);
    std::ranges::copy(recip_pk, material.begin() + kAeadKeySize * 2);
    wipe(shared);
    const auto digest = sha256(material);
    wipe(material);
    SecretKey out;
    out.bytes = digest;
    return out;
}
}  // namespace

es::common::Result<X25519Keypair> x25519_keypair() {
    const PkeyCtx ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr));
    EVP_PKEY* raw = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) != 1 || EVP_PKEY_keygen(ctx.get(), &raw) != 1) {
        return fail(Errc::crypto_failure, "x25519 keygen");
    }
    const Pkey key(raw);
    X25519Keypair out;
    std::size_t pk_len = out.public_key.size();
    std::size_t sk_len = out.private_key.bytes.size();
    if (EVP_PKEY_get_raw_public_key(key.get(), out.public_key.data(), &pk_len) != 1 ||
        pk_len != out.public_key.size() ||
        EVP_PKEY_get_raw_private_key(key.get(), out.private_key.bytes.data(), &sk_len) != 1 ||
        sk_len != out.private_key.bytes.size()) {
        return fail(Errc::crypto_failure, "x25519 export");
    }
    return out;
}

es::common::Result<X25519Sealed> x25519_seal(std::span<const std::uint8_t, kAeadKeySize> recipient_pk,
                                             std::span<const std::uint8_t> aad,
                                             std::span<const std::uint8_t> plain) {
    const auto eph = x25519_keypair();
    if (!eph) {
        return std::unexpected(eph.error());
    }
    const auto aes = x25519_derive_aes(eph->private_key, recipient_pk, eph->public_key, recipient_pk);
    if (!aes) {
        return std::unexpected(aes.error());
    }
    const auto box = aead_seal(*aes, aad, plain);
    if (!box) {
        return std::unexpected(box.error());
    }
    return X25519Sealed{eph->public_key, *box};
}

es::common::Result<std::vector<std::uint8_t>> x25519_open(const X25519Keypair& recipient,
                                                          std::span<const std::uint8_t> aad,
                                                          const X25519Sealed& sealed) {
    const auto aes = x25519_derive_aes(recipient.private_key, sealed.ephemeral_public,
                                       sealed.ephemeral_public, recipient.public_key);
    if (!aes) {
        return std::unexpected(aes.error());
    }
    return aead_open(*aes, aad, sealed.box);
}

}  // namespace es::crypto
