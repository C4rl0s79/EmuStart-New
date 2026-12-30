#include "ca_tls.hpp"

#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Po windows.h: korzysta z jego typów.
#include <wincrypt.h>
#else
#include <filesystem>
#include <system_error>
#endif

namespace es::net::detail {

namespace {

#ifdef _WIN32
void add_system_roots(X509_STORE* store) {
    HCERTSTORE system = CertOpenSystemStoreW(0, L"ROOT");
    if (system == nullptr) {
        return;  // brak magazynu: każde połączenie skończy się błędem weryfikacji, nie zaufaniem
    }
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(system, cert)) != nullptr) {
        const unsigned char* der = cert->pbCertEncoded;
        X509* x = d2i_X509(nullptr, &der, static_cast<long>(cert->cbCertEncoded));
        if (x != nullptr) {
            X509_STORE_add_cert(store, x);
            X509_free(x);
        }
    }
    CertCloseStore(system, 0);
}
#else
void add_system_roots(X509_STORE* store) {
    // Android 14+: aktualizowane razem z modułem Conscrypt; starsze: obraz systemu.
    for (const char* dir : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
        bool any = false;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            BIO* bio = BIO_new_file(it->path().c_str(), "r");
            if (bio == nullptr) {
                continue;
            }
            if (X509* x = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr); x != nullptr) {
                any = X509_STORE_add_cert(store, x) == 1 || any;
                X509_free(x);
            }
            BIO_free(bio);
        }
        if (any) {
            return;
        }
    }
}
#endif

void add_pem(X509_STORE* store, const std::string& pem) {
    if (pem.empty()) {
        return;
    }
    BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    while (X509* x = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr)) {
        X509_STORE_add_cert(store, x);
        X509_free(x);
    }
    BIO_free(bio);
}

struct StoreFree {
    void operator()(X509_STORE* s) const noexcept { X509_STORE_free(s); }
};

}  // namespace

void add_roots(X509_STORE* store, const std::string& extra_pem) {
    add_system_roots(store);
    add_pem(store, extra_pem);
}

void ca_context(boost::asio::ssl::context& ctx, const std::string& extra_pem) {
    SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_2_VERSION);
    ctx.set_verify_mode(boost::asio::ssl::verify_peer);
    if (!extra_pem.empty()) {
        add_roots(SSL_CTX_get_cert_store(ctx.native_handle()), extra_pem);
        return;
    }
    static const std::unique_ptr<X509_STORE, StoreFree> roots = [] {
        std::unique_ptr<X509_STORE, StoreFree> s(X509_STORE_new());
        add_system_roots(s.get());
        return s;
    }();
    SSL_CTX_set1_cert_store(ctx.native_handle(), roots.get());
}

bool expect_host(SSL* ssl, const std::string& host) {
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    return SSL_set_tlsext_host_name(ssl, host.c_str()) == 1 && SSL_set1_host(ssl, host.c_str()) == 1;
}

}  // namespace es::net::detail
