#include "ca_tls.hpp"

#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <memory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Po windows.h: korzysta z jego typów.
#include <wincrypt.h>

namespace es::net::detail {

namespace {

void add_windows_roots(X509_STORE* store) {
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
    add_windows_roots(store);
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
        add_windows_roots(s.get());
        return s;
    }();
    SSL_CTX_set1_cert_store(ctx.native_handle(), roots.get());
}

bool expect_host(SSL* ssl, const std::string& host) {
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    return SSL_set_tlsext_host_name(ssl, host.c_str()) == 1 && SSL_set1_host(ssl, host.c_str()) == 1;
}

}  // namespace es::net::detail
