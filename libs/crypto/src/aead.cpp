#include "es/crypto/aead.hpp"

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

}  // namespace es::crypto
