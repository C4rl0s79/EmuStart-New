#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace es::crypto {

enum class HashAlgorithm { sha256, sha1, md5 };

constexpr std::size_t digest_size(HashAlgorithm a) noexcept {
    switch (a) {
        case HashAlgorithm::sha256:
            return 32;
        case HashAlgorithm::sha1:
            return 20;
        case HashAlgorithm::md5:
            return 16;
    }
    return 0;
}

// Skrót liczony strumieniowo (OpenSSL EVP). Obiekt można przenosić, nie kopiować. Po `finalize()` dalsze
// `update`/`finalize` rzucają std::logic_error. Błąd OpenSSL (praktycznie tylko brak pamięci) rzuca
// std::runtime_error: nie zależy od danych wejściowych.
//
// SHA-1 i MD5 wyłącznie do zgodności z DAT i manifestami zewnętrznymi (GOG, ROM-y), NIGDY do
// uwierzytelniania, podpisów, tokenów ani zaufania do danych; zaufanie opiera się na SHA-256.
template <HashAlgorithm A>
class Hasher {
public:
    using Digest = std::array<std::uint8_t, digest_size(A)>;

    Hasher();
    ~Hasher();
    Hasher(Hasher&&) noexcept;
    Hasher& operator=(Hasher&&) noexcept;
    Hasher(const Hasher&) = delete;
    Hasher& operator=(const Hasher&) = delete;

    Hasher& update(std::span<const std::uint8_t> data);
    Hasher& update(std::string_view data);
    [[nodiscard]] Digest finalize();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

extern template class Hasher<HashAlgorithm::sha256>;
extern template class Hasher<HashAlgorithm::sha1>;
extern template class Hasher<HashAlgorithm::md5>;

using Sha256 = Hasher<HashAlgorithm::sha256>;
using Sha1 = Hasher<HashAlgorithm::sha1>;
using Md5 = Hasher<HashAlgorithm::md5>;

using Sha256Digest = Sha256::Digest;
using Sha1Digest = Sha1::Digest;
using Md5Digest = Md5::Digest;

[[nodiscard]] Sha256Digest sha256(std::span<const std::uint8_t> data);
[[nodiscard]] Sha256Digest sha256(std::string_view data);
[[nodiscard]] Sha1Digest sha1(std::span<const std::uint8_t> data);
[[nodiscard]] Sha1Digest sha1(std::string_view data);
[[nodiscard]] Md5Digest md5(std::span<const std::uint8_t> data);
[[nodiscard]] Md5Digest md5(std::string_view data);

}  // namespace es::crypto
