#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace es::crypto {

inline constexpr std::size_t kEd25519PublicKeySize = 32;
inline constexpr std::size_t kEd25519SignatureSize = 64;

// Weryfikacja podpisu Ed25519 (RFC 8032, wariant "pure") kluczem publicznym. Zwraca `true` tylko dla
// poprawnego podpisu. Przed OpenSSL sprawdzamy jawnie długości (32 i 64 bajty) oraz S < L (bajty 32..63
// podpisu, little-endian, RFC 8032 §5.1.7), więc podpis niekanoniczny (S + L) jest odrzucany niezależnie od
// wersji OpenSSL. Każdy błąd (zła długość, S >= L, klucz spoza krzywej, błąd OpenSSL) daje `false`.
// Podpisywania nie ma po stronie aplikacji.
[[nodiscard]] bool ed25519_verify(std::span<const std::uint8_t> public_key,
                                  std::span<const std::uint8_t> message,
                                  std::span<const std::uint8_t> signature) noexcept;

}  // namespace es::crypto
