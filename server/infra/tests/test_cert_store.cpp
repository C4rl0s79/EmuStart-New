// Certyfikat TLS serwera (ADR 0006): pin SPKI stały między uruchomieniami, klucz tylko w sejfie DPAPI.
#include "temp_dir.hpp"

#include "es/srv/infra/cert_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

using namespace es::srv::infra;
namespace fs = std::filesystem;

namespace {

const CertSubject kSubject{{"emustart.lan", "localhost"}, {"127.0.0.1", "192.168.1.10"}};

}  // namespace

TEST_CASE("Certyfikat: tworzony raz, pin SPKI staly po ponownym otwarciu i odnowieniu", "[fast][tls]") {
    const testing::TempDir dir;
    auto secrets = SecretStore::open(dir.file("secrets.bin")).value();
    CertStore store(dir.path() / "tls", secrets);
    const auto first = store.load_or_create(kSubject);
    REQUIRE(first.has_value());
    CHECK(first->spki_sha256.size() == 64);
    CHECK(first->cert_pem.starts_with("-----BEGIN CERTIFICATE-----"));
    CHECK(spki_sha256_of_cert(first->cert_pem).value() == first->spki_sha256);

    auto reopened_secrets = SecretStore::open(dir.file("secrets.bin")).value();
    CertStore again(dir.path() / "tls", reopened_secrets);
    const auto second = again.load_or_create(kSubject);
    REQUIRE(second.has_value());
    CHECK(second->spki_sha256 == first->spki_sha256);
    CHECK(second->cert_pem == first->cert_pem);

    const auto renewed = again.renew(CertSubject{{"nowa.nazwa"}, {}});
    REQUIRE(renewed.has_value());
    CHECK(renewed->spki_sha256 == first->spki_sha256);  // ten sam klucz, ten sam pin
    CHECK(renewed->cert_pem != first->cert_pem);
}

TEST_CASE("Certyfikat: klucz prywatny nie lezy jawnie na dysku", "[fast][tls]") {
    const testing::TempDir dir;
    auto secrets = SecretStore::open(dir.file("secrets.bin")).value();
    CertStore store(dir.path() / "tls", secrets);
    REQUIRE(store.load_or_create(kSubject).has_value());
    for (const auto& entry : fs::recursive_directory_iterator(dir.path())) {
        if (entry.is_regular_file()) {
            INFO(entry.path().string());
            CHECK(testing::read_file(entry.path()).find("PRIVATE KEY") == std::string::npos);
        }
    }
}

TEST_CASE("Certyfikat: certyfikat bez klucza i obcy certyfikat to mismatch", "[fast][tls]") {
    const testing::TempDir dir;
    auto secrets = SecretStore::open(dir.file("secrets.bin")).value();
    CertStore store(dir.path() / "tls", secrets);
    REQUIRE(store.load_or_create(kSubject).has_value());

    // Klucz usunięty z sejfu: nie powstaje po cichu nowy (zmieniłby pin wszystkich urządzeń).
    REQUIRE(secrets.erase(CertStore::kKeySecret).has_value());
    CHECK(store.load_or_create(kSubject).error().code == CertErrc::mismatch);

    // Inny klucz w sejfie niż w certyfikacie.
    const testing::TempDir other;
    auto other_secrets = SecretStore::open(other.file("secrets.bin")).value();
    CertStore other_store(other.path() / "tls", other_secrets);
    REQUIRE(other_store.load_or_create(kSubject).has_value());
    REQUIRE(secrets.set(CertStore::kKeySecret, *other_secrets.get(CertStore::kKeySecret)).has_value());
    CHECK(store.load_or_create(kSubject).error().code == CertErrc::mismatch);
}
