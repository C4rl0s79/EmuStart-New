// 8-1: wydanie klienta przeciw prawdziwemu es-server: podpis, wersje, pobranie kawałkami, wznowienie.
#include "server_fixture.hpp"

#include "es/cli/app/client_update.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <boost/json.hpp>
#include <openssl/evp.h>

#include <fstream>
#include <memory>

using namespace es::cli;
using namespace es_cli_test;

namespace {

struct Signer {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"),
                                                            &EVP_PKEY_free};

    [[nodiscard]] std::string public_hex() const {
        std::vector<std::uint8_t> out(32);
        std::size_t n = out.size();
        REQUIRE(EVP_PKEY_get_raw_public_key(key.get(), out.data(), &n) == 1);
        return es::crypto::to_hex(out);
    }
    [[nodiscard]] std::string document(const std::string& release) const {
        const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
        std::vector<std::uint8_t> sig(64);
        std::size_t n = sig.size();
        REQUIRE(EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        REQUIRE(EVP_DigestSign(ctx.get(), sig.data(), &n,
                               reinterpret_cast<const unsigned char*>(release.data()), release.size()) == 1);
        return boost::json::serialize(
            boost::json::object{{"release", release}, {"signature", es::crypto::to_hex(sig)}});
    }
};

std::string zip_of(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out(1U << 20U, '\0');
    std::size_t used = 0;
    archive* a = archive_write_new();
    archive_write_set_format_zip(a);
    REQUIRE(archive_write_open_memory(a, out.data(), out.size(), &used) == ARCHIVE_OK);
    for (const auto& [name, text] : files) {
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, name.c_str());
        archive_entry_set_size(e, static_cast<la_int64_t>(text.size()));
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        REQUIRE(archive_write_header(a, e) == ARCHIVE_OK);
        archive_write_data(a, text.data(), text.size());
        archive_entry_free(e);
    }
    archive_write_close(a);
    archive_write_free(a);
    out.resize(used);
    return out;
}

struct Rig {
    Fixture f;
    Signer signer;
    app::Session session{enrolled(f), quick()};
    std::filesystem::path root = f.dir.path / "klient";
    std::string zip = zip_of({{"es-client.exe", "nowy"}, {"es-launcher.exe", "l"}, {"qml/A.qml", "a"}});

    Rig() {
        std::filesystem::create_directories(root);
        std::filesystem::copy_file(ES_EXTRACT_EXE, root / "es-extract.exe");
        std::filesystem::create_directories(clients());
        publish("0.1.7");
    }
    [[nodiscard]] std::filesystem::path clients() const { return f.dir.path / "server" / "clients"; }
    void publish(const std::string& version, const std::string& product = "es-client") {
        const std::string name = "EmuStart-" + version + "-windows.zip";
        std::ofstream(clients() / name, std::ios::binary) << zip;
        const std::string release = boost::json::serialize(
            boost::json::object{{"api", 1},
                                {"product", product},
                                {"platform", "windows"},
                                {"version", version},
                                {"file", name},
                                {"size", static_cast<std::int64_t>(zip.size())},
                                {"sha256", es::crypto::to_hex(es::crypto::sha256(zip))}});
        std::ofstream(clients() / "windows.json", std::ios::binary) << signer.document(release);
    }
    app::ClientUpdater updater(const std::string& installed = "0.1.6") {
        return {session, root, {.key = signer.public_hex(), .installed = installed, .piece = 100}};
    }
};

}  // namespace

TEST_CASE("8-1: numer wersji", "[fast][client_update]") {
    CHECK(app::parse_version("0.1.10") > app::parse_version("0.1.9"));
    CHECK(app::parse_version("1.0.0") > app::parse_version("0.9.999"));
    for (const char* bad : {"", "1", "1.2", "1.2.", "1.2.3.4", "1.2.-3", "1.2.x", "1.2.99999999999"}) {
        CHECK_FALSE(app::parse_version(bad).has_value());
    }
    CHECK(app::kReleaseKey.size() == 64);
}

TEST_CASE("8-1: tylko nowsze wydanie z naszym podpisem", "[fast][client_update]") {
    Rig r;
    const auto found = r.updater().check();
    REQUIRE_OK(found);
    REQUIRE(found->has_value());
    CHECK((*found)->version == "0.1.7");
    CHECK_FALSE(r.updater("0.1.7").check().value().has_value());
    CHECK_FALSE(r.updater("0.2.0").check().value().has_value());

    app::ClientUpdater real(r.session, r.root, {.key = std::string(app::kReleaseKey), .installed = "0.1.6"});
    CHECK_FALSE(real.check().has_value());  // podpis innym kluczem
    r.publish("0.1.8", "es-server");        // inny program: serwer go nie podaje, a klient i tak by odrzucił
    CHECK_FALSE(r.updater().check().value().has_value());
    std::ifstream in(r.clients() / "windows.json", std::ios::binary);
    const std::string other{std::istreambuf_iterator<char>(in), {}};
    in.close();
    CHECK_FALSE(app::parse_client_release(other, r.signer.public_hex()).has_value());

    std::filesystem::remove(r.clients() / "windows.json");
    CHECK_FALSE(r.updater().check().value().has_value());
}

TEST_CASE("8-1: pobranie kawalkami, przerwanie i wznowienie", "[fast][client_update]") {
    Rig r;
    auto up = r.updater();
    const auto release = up.check().value().value();
    REQUIRE(release.size > 200);
    std::uint64_t seen = 0;
    const auto progress = [&](std::uint64_t done, std::uint64_t) { seen = done; };
    const auto cut = up.download(release, progress, [&] { return seen >= 200; });
    REQUIRE_FALSE(cut.has_value());
    CHECK(cut.error().code == app::ClientErrc::paused);
    CHECK(seen == 200);
    int pieces = 0;
    REQUIRE_OK(up.download(release,
                           [&](std::uint64_t done, std::uint64_t) {
                               ++pieces;
                               seen = done;
                           },
                           {}));
    CHECK(seen == release.size);
    CHECK(pieces == static_cast<int>((release.size - 200 + 99) / 100));  // od miejsca przerwania
    CHECK(std::filesystem::exists(r.root / "update" / "new" / "qml" / "A.qml"));
}

TEST_CASE("8-1: podmieniony plik na serwerze nie przechodzi", "[fast][client_update]") {
    Rig r;
    auto up = r.updater();
    const auto release = up.check().value().value();
    std::string other = r.zip;
    other[40] = static_cast<char>(other[40] ^ 1);
    std::ofstream(r.clients() / "EmuStart-0.1.7-windows.zip", std::ios::binary) << other;
    CHECK_FALSE(up.download(release, {}, {}).has_value());
    CHECK_FALSE(std::filesystem::exists(r.root / "update" / "new"));
    r.zip = other;
    r.publish("0.1.8");  // nowe wydanie w trakcie pobierania starego
    const auto changed = up.download(release, {}, {});
    REQUIRE_FALSE(changed.has_value());
    CHECK(changed.error().code == app::ClientErrc::version_gone);
}
