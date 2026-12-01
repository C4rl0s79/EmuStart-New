#pragma once

// Pin TLS (ADR 0006, T-12): SHA-256 klucza publicznego certyfikatu (DER SubjectPublicKeyInfo), hex małymi
// literami. Jedna reguła dla serwera (wypisuje pin) i klienta (sprawdza go w handshake).

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace es::crypto {

// `cert_der` = certyfikat X.509 w DER; nullopt, gdy to nie jest poprawny certyfikat.
[[nodiscard]] std::optional<std::string> spki_sha256_hex(std::span<const std::uint8_t> cert_der);

}  // namespace es::crypto
