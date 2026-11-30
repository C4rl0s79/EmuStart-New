#include "es/srv/infra/cert_store.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <fstream>
#include <iterator>
#include <memory>

namespace es::srv::infra {

namespace {

struct Free {
    void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
    void operator()(X509* p) const noexcept { X509_free(p); }
    void operator()(BIO* p) const noexcept { BIO_free(p); }
    void operator()(BIGNUM* p) const noexcept { BN_free(p); }
    void operator()(X509_EXTENSION* p) const noexcept { X509_EXTENSION_free(p); }
};
template <class T>
using Ptr = std::unique_ptr<T, Free>;

std::unexpected<CertError> fail(CertErrc code, std::string message) {
    return std::unexpected(CertError{code, std::move(message)});
}

std::string bio_string(BIO* bio) {
    char* data = nullptr;
    const long n = BIO_get_mem_data(bio, &data);
    return std::string(data, static_cast<std::size_t>(n));
}

CertResult<std::string> spki_hex(EVP_PKEY* key) {
    unsigned char* der = nullptr;
    const int n = i2d_PUBKEY(key, &der);
    if (n <= 0) {
        return fail(CertErrc::crypto_error, "i2d_PUBKEY");
    }
    const auto digest = crypto::sha256(std::span<const std::uint8_t>(der, static_cast<std::size_t>(n)));
    OPENSSL_free(der);
    return crypto::to_hex(digest);
}

bool add_ext(X509* cert, int nid, const std::string& value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
    const Ptr<X509_EXTENSION> ext(X509V3_EXT_conf_nid(nullptr, &ctx, nid, value.c_str()));
    return ext && X509_add_ext(cert, ext.get(), -1) == 1;
}

// Certyfikat własny dla klucza: 10 lat, CN „EmuStart Server”, SAN z nazw i adresów, tylko serverAuth.
CertResult<std::string> make_cert(EVP_PKEY* key, const CertSubject& subject) {
    const Ptr<X509> cert(X509_new());
    auto serial = crypto::random_bytes(16);
    if (!cert || !serial) {
        return fail(CertErrc::crypto_error, "X509_new albo CSPRNG");
    }
    (*serial)[0] &= 0x7FU;  // numer seryjny dodatni
    const Ptr<BIGNUM> bn(BN_bin2bn(serial->data(), static_cast<int>(serial->size()), nullptr));
    std::string san;
    for (const std::string& d : subject.dns_names) {
        san += (san.empty() ? "" : ",") + std::string("DNS:") + d;
    }
    for (const std::string& ip : subject.ip_addresses) {
        san += (san.empty() ? "" : ",") + std::string("IP:") + ip;
    }
    if (san.empty()) {
        san = "DNS:localhost";
    }
    X509_NAME* name = X509_get_subject_name(cert.get());
    const bool ok =
        bn && X509_set_version(cert.get(), 2) == 1 &&
        BN_to_ASN1_INTEGER(bn.get(), X509_get_serialNumber(cert.get())) &&
        X509_gmtime_adj(X509_getm_notBefore(cert.get()), -60) &&
        X509_gmtime_adj(X509_getm_notAfter(cert.get()), 3650L * 24 * 3600) &&
        X509_set_pubkey(cert.get(), key) == 1 &&
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                   reinterpret_cast<const unsigned char*>("EmuStart Server"),  // NOLINT
                                   -1, -1, 0) == 1 &&
        X509_set_issuer_name(cert.get(), name) == 1 &&
        add_ext(cert.get(), NID_basic_constraints, "critical,CA:FALSE") &&
        add_ext(cert.get(), NID_key_usage, "critical,digitalSignature") &&
        add_ext(cert.get(), NID_ext_key_usage, "serverAuth") &&
        add_ext(cert.get(), NID_subject_alt_name, san) && X509_sign(cert.get(), key, EVP_sha256()) > 0;
    if (!ok) {
        return fail(CertErrc::crypto_error, "budowa certyfikatu");
    }
    const Ptr<BIO> out(BIO_new(BIO_s_mem()));
    if (!out || PEM_write_bio_X509(out.get(), cert.get()) != 1) {
        return fail(CertErrc::crypto_error, "PEM certyfikatu");
    }
    return bio_string(out.get());
}

CertResult<void> write_file(const std::filesystem::path& path, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            return fail(CertErrc::io_error, "zapis certyfikatu");
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        return fail(CertErrc::io_error, "podmiana certyfikatu");
    }
    return {};
}

Ptr<EVP_PKEY> read_key(std::string_view pem) {
    const Ptr<BIO> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    return Ptr<EVP_PKEY>(bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr) : nullptr);
}

Ptr<X509> read_cert(std::string_view pem) {
    const Ptr<BIO> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    return Ptr<X509>(bio ? PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr) : nullptr);
}

}  // namespace

CertResult<std::string> spki_sha256_of_cert(std::string_view cert_pem) {
    const Ptr<X509> cert = read_cert(cert_pem);
    if (!cert) {
        return fail(CertErrc::crypto_error, "niepoprawny certyfikat PEM");
    }
    return spki_hex(X509_get0_pubkey(cert.get()));
}

CertResult<TlsMaterial> CertStore::load_or_create(const CertSubject& subject) {
    std::error_code ec;
    const bool have_cert = std::filesystem::exists(cert_path(), ec);
    const std::optional<SecretValue> have_key = secrets_->get(kKeySecret);
    if (have_cert != have_key.has_value()) {
        return fail(CertErrc::mismatch, "jest certyfikat bez klucza albo klucz bez certyfikatu");
    }
    if (!have_cert) {
        const Ptr<EVP_PKEY> key(EVP_EC_gen("P-256"));
        if (!key) {
            return fail(CertErrc::crypto_error, "generowanie klucza EC P-256");
        }
        const Ptr<BIO> out(BIO_new(BIO_s_mem()));
        if (!out ||
            PEM_write_bio_PrivateKey(out.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
            return fail(CertErrc::crypto_error, "PEM klucza");
        }
        SecretValue key_pem(bio_string(out.get()));
        auto cert = make_cert(key.get(), subject);
        if (!cert) {
            return std::unexpected(cert.error());
        }
        // Najpierw klucz (sejf, zapis atomowy), potem certyfikat: przerwanie zostawia klucz bez certyfikatu,
        // co następne uruchomienie zgłasza jako `mismatch` zamiast tworzyć nowy klucz po cichu.
        if (auto saved = secrets_->set(kKeySecret, key_pem); !saved) {
            return fail(CertErrc::io_error, "zapis klucza w sejfie: " + saved.error().message);
        }
        if (auto written = write_file(cert_path(), *cert); !written) {
            return std::unexpected(written.error());
        }
        auto spki = spki_hex(key.get());
        if (!spki) {
            return std::unexpected(spki.error());
        }
        return TlsMaterial{std::move(*cert), std::move(key_pem), std::move(*spki)};
    }
    std::ifstream in(cert_path(), std::ios::binary);
    std::string cert_pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const Ptr<X509> cert = read_cert(cert_pem);
    const Ptr<EVP_PKEY> key = read_key(have_key->reveal());
    if (!cert || !key) {
        return fail(CertErrc::crypto_error, "nie da się odczytać certyfikatu albo klucza");
    }
    if (X509_check_private_key(cert.get(), key.get()) != 1) {
        return fail(CertErrc::mismatch, "klucz w sejfie nie pasuje do certyfikatu");
    }
    auto spki = spki_hex(key.get());
    if (!spki) {
        return std::unexpected(spki.error());
    }
    return TlsMaterial{std::move(cert_pem), *have_key, std::move(*spki)};
}

CertResult<TlsMaterial> CertStore::renew(const CertSubject& subject) {
    const std::optional<SecretValue> have_key = secrets_->get(kKeySecret);
    if (!have_key) {
        return fail(CertErrc::mismatch, "brak klucza do odnowienia");
    }
    const Ptr<EVP_PKEY> key = read_key(have_key->reveal());
    if (!key) {
        return fail(CertErrc::crypto_error, "nie da się odczytać klucza");
    }
    auto cert = make_cert(key.get(), subject);
    if (!cert) {
        return std::unexpected(cert.error());
    }
    if (auto written = write_file(cert_path(), *cert); !written) {
        return std::unexpected(written.error());
    }
    auto spki = spki_hex(key.get());
    if (!spki) {
        return std::unexpected(spki.error());
    }
    return TlsMaterial{std::move(*cert), *have_key, std::move(*spki)};
}

}  // namespace es::srv::infra
