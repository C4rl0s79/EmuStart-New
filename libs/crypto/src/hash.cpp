#include "es/crypto/hash.hpp"

#include <openssl/evp.h>

#include <stdexcept>
#include <utility>

namespace es::crypto {

namespace {

const EVP_MD* md_for(HashAlgorithm a) noexcept {
    switch (a) {
        case HashAlgorithm::sha256:
            return EVP_sha256();
        case HashAlgorithm::sha1:
            return EVP_sha1();
        case HashAlgorithm::md5:
            return EVP_md5();
    }
    return nullptr;
}

struct CtxDeleter {
    void operator()(EVP_MD_CTX* ctx) const noexcept { EVP_MD_CTX_free(ctx); }
};

}  // namespace

template <HashAlgorithm A>
struct Hasher<A>::Impl {
    std::unique_ptr<EVP_MD_CTX, CtxDeleter> ctx;
    bool finalized = false;
};

template <HashAlgorithm A>
Hasher<A>::Hasher() : impl_(std::make_unique<Impl>()) {
    impl_->ctx.reset(EVP_MD_CTX_new());
    if (!impl_->ctx || EVP_DigestInit_ex(impl_->ctx.get(), md_for(A), nullptr) != 1) {
        throw std::runtime_error("EVP_DigestInit_ex nie powiodło się");
    }
}

template <HashAlgorithm A>
Hasher<A>::~Hasher() = default;

template <HashAlgorithm A>
Hasher<A>::Hasher(Hasher&&) noexcept = default;

template <HashAlgorithm A>
Hasher<A>& Hasher<A>::operator=(Hasher&&) noexcept = default;

template <HashAlgorithm A>
Hasher<A>& Hasher<A>::update(std::span<const std::uint8_t> data) {
    if (!impl_ || impl_->finalized) {
        throw std::logic_error("Hasher: update po finalize");
    }
    if (!data.empty() && EVP_DigestUpdate(impl_->ctx.get(), data.data(), data.size()) != 1) {
        throw std::runtime_error("EVP_DigestUpdate nie powiodło się");
    }
    return *this;
}

template <HashAlgorithm A>
Hasher<A>& Hasher<A>::update(std::string_view data) {
    return update(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
}

template <HashAlgorithm A>
typename Hasher<A>::Digest Hasher<A>::finalize() {
    if (!impl_ || impl_->finalized) {
        throw std::logic_error("Hasher: powtórne finalize");
    }
    Digest out{};
    unsigned int len = 0;
    if (EVP_DigestFinal_ex(impl_->ctx.get(), out.data(), &len) != 1 || len != out.size()) {
        throw std::runtime_error("EVP_DigestFinal_ex nie powiodło się");
    }
    impl_->finalized = true;
    return out;
}

template class Hasher<HashAlgorithm::sha256>;
template class Hasher<HashAlgorithm::sha1>;
template class Hasher<HashAlgorithm::md5>;

Sha256Digest sha256(std::span<const std::uint8_t> data) {
    return Sha256().update(data).finalize();
}
Sha256Digest sha256(std::string_view data) {
    return Sha256().update(data).finalize();
}
Sha1Digest sha1(std::span<const std::uint8_t> data) {
    return Sha1().update(data).finalize();
}
Sha1Digest sha1(std::string_view data) {
    return Sha1().update(data).finalize();
}
Md5Digest md5(std::span<const std::uint8_t> data) {
    return Md5().update(data).finalize();
}
Md5Digest md5(std::string_view data) {
    return Md5().update(data).finalize();
}

}  // namespace es::crypto
