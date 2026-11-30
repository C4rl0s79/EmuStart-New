#pragma once

// Certyfikat TLS serwera (ADR 0006, THREAT-MODEL T-12, T-13): własny certyfikat EC P-256 (bez CA), klient
// przypina SHA-256 klucza publicznego (SPKI), nie certyfikatu. Klucz prywatny leży w sejfie `secrets.bin`
// (DPAPI konta serwera, nazwa `tls.private_key`), certyfikat jawnie w `<dir>/cert.pem`. Odnowienie
// certyfikatu z tym samym kluczem nie zmienia pinu; nowy klucz to nowy pin (ponowna rejestracja urządzeń,
// procedura w panelu).

#include "es/srv/infra/secret_store.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace es::srv::infra {

enum class CertErrc { io_error, crypto_error, mismatch };

struct CertError {
    CertErrc code = CertErrc::io_error;
    std::string message;
};

template <class T>
using CertResult = std::expected<T, CertError>;

struct TlsMaterial {
    std::string cert_pem;
    SecretValue key_pem;
    std::string spki_sha256;  // 64 znaki hex małymi literami
};

// Nazwy i adresy w SAN certyfikatu (np. "emustart.lan", "192.168.1.10", "100.101.102.103").
struct CertSubject {
    std::vector<std::string> dns_names;
    std::vector<std::string> ip_addresses;
};

class CertStore {
public:
    static constexpr std::string_view kKeySecret = "tls.private_key";

    CertStore(std::filesystem::path dir, SecretStore& secrets) : dir_(std::move(dir)), secrets_(&secrets) {}

    // Wczytuje certyfikat i klucz; gdy brak obu — tworzy nowe. Certyfikat bez klucza (albo odwrotnie) albo
    // klucz niepasujący do certyfikatu → `mismatch` (nic nie jest nadpisywane po cichu).
    [[nodiscard]] CertResult<TlsMaterial> load_or_create(const CertSubject& subject);

    // Nowy certyfikat dla istniejącego klucza (np. zmiana adresów w SAN); pin bez zmian.
    [[nodiscard]] CertResult<TlsMaterial> renew(const CertSubject& subject);

    [[nodiscard]] std::filesystem::path cert_path() const { return dir_ / "cert.pem"; }

private:
    std::filesystem::path dir_;
    SecretStore* secrets_;
};

// SHA-256 SPKI certyfikatu PEM (hex) — to samo, co liczy klient przy przypięciu.
[[nodiscard]] CertResult<std::string> spki_sha256_of_cert(std::string_view cert_pem);

}  // namespace es::srv::infra
