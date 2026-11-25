#include "es/crypto/random.hpp"

#include "es/crypto/base64.hpp"

#include <openssl/rand.h>

#include <limits>

namespace es::crypto {

es::common::Result<void> random_fill(std::span<std::uint8_t> out) {
    if (out.empty()) {
        return {};
    }
    if (out.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return es::common::fail(es::common::Errc::invalid_argument, "random_fill: zbyt duży bufor");
    }
    if (RAND_bytes(out.data(), static_cast<int>(out.size())) != 1) {
        return es::common::fail(es::common::Errc::random_failure, "RAND_bytes nie powiodło się");
    }
    return {};
}

es::common::Result<std::vector<std::uint8_t>> random_bytes(std::size_t n) {
    std::vector<std::uint8_t> out(n);
    if (auto r = random_fill(out); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return out;
}

es::common::Result<std::string> random_token(std::size_t nbytes) {
    if (nbytes < 16) {
        return es::common::fail(es::common::Errc::invalid_argument, "random_token: minimum 16 bajtów");
    }
    if (nbytes > kMaxTokenBytes) {
        return es::common::fail(es::common::Errc::invalid_argument, "random_token: maksimum 1024 bajty");
    }
    auto bytes = random_bytes(nbytes);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    return base64url_encode(*bytes);
}

}  // namespace es::crypto
